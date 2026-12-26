// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "config/cli.h"
#include "config/cli_helpers.h"
#include "config/common_types.h"
#include "config/utils.h"
#include "utils/core.h"
#include "core/error.h"
#include "core/CaseInsensitiveLess.h"
#include "stats/core.h"
#include "utils/version.h"
#include <CLI/CLI.hpp>
#include <charconv>
#include <cctype>
#include <algorithm>
#include <iostream>
#include <limits>
#include <string_view>
#include <sstream>
#include <regex>
#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

#ifndef PROJECT_VERSION
#define PROJECT_VERSION "0.0.0-dev"
#endif

using namespace ErrorCode;

namespace {

template <typename T>
CLI::Validator decimalInteger(T minimum) {
    return CLI::Validator([minimum](std::string& value) -> std::string {
        T number{};
        const char* begin = value.data();
        const char* end = begin + value.size();
        if (value.size() > 1 && value[0] == '+' && value[1] >= '0' && value[1] <= '9') ++begin;
        const auto [ptr, ec] = std::from_chars(begin, end, number);
        if (ec != std::errc{} || ptr != end || number < minimum) {
            return "Value " + value + " not in range [" + std::to_string(minimum) + " - " +
                   std::to_string(std::numeric_limits<T>::max()) + "]";
        }
        // CLI11 would otherwise interpret a leading zero as octal when storing the value.
        value = std::to_string(number);
        return {};
    }, minimum == 0 ? "NONNEGATIVE" : "POSITIVE");
}

Result<void> applyStatisticsOptions(CLIConfig::CLIOptions& appOptions,
                                    LogAnalyzerSettings& settings, int statsWindowSec, int gapDurationMs) {
    // Process statistics
    for (const auto& statStr : appOptions.enabledStatistics) {
        auto statConfig = CLIConfigHelpers::parseStatisticConfig(statStr);
        if (statConfig) {
            settings.statisticConfigs.push_back(*statConfig);
        } else {
            return std::unexpected(ErrorCode::Error(::Code::InvalidCLIOption, "Invalid statistic configuration: " + statStr));
        }
    }
    
    appOptions.applyTopMessagesCount(settings);

    if (statsWindowSec > 0) {
        std::cerr << "Warning: --stats-window is deprecated. Use --stats time_bucket_histogram:"
                  << statsWindowSec << " instead.\n";
        StatisticConfig sc;
        sc.type = StatisticType::TIME_BUCKET_HISTOGRAM;
        sc.params["bucket"] = std::to_string(statsWindowSec);
        settings.statisticConfigs.push_back(sc);
        appOptions.statsWindow = std::chrono::seconds(statsWindowSec);
    }
    
    if (gapDurationMs > 0) {
        appOptions.findGapsDuration = std::chrono::milliseconds(gapDurationMs);
        StatisticConfig sc;
        sc.type = StatisticType::FIND_GAPS;
        sc.params["threshold_ms"] = std::to_string(gapDurationMs);
        settings.statisticConfigs.push_back(sc);
    }

    return {};
}

Result<void> applyTimeRangeOptions(CLIConfig::CLIOptions& appOptions,
                                   const std::string& sinceStr, const std::string& durationStr) {
    // Post-processing options
    if (!sinceStr.empty()) {
        if (appOptions.startTime.has_value()) {
            return std::unexpected(ErrorCode::Error(::Code::InvalidCLIOption, "--since and --start cannot be used together."));
        }
        auto parsedSince = Utils::parseDuration(sinceStr, false);
        if (!parsedSince) {
            std::string message = "--since: " + parsedSince.error().message;
            if (parsedSince.error().code != ::Code::ConversionError) {
                message += "; use --start for a date or timestamp";
            }
            return std::unexpected(ErrorCode::Error(::Code::InvalidCLIOption, std::move(message)));
        }
        auto shifted = Utils::checkedShiftTime(std::chrono::system_clock::now(), *parsedSince, true);
        if (!shifted) {
            return std::unexpected(ErrorCode::Error(shifted.error().code, "--since: " + shifted.error().message));
        }
        appOptions.startTime = *shifted;
    }

    if (!durationStr.empty()) {
        auto parsedDuration = Utils::parseDuration(durationStr, false);
        if (parsedDuration) {
            appOptions.duration = *parsedDuration;
        } else {
            return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, "--duration: " + parsedDuration.error().message));
        }
    }

    if (appOptions.duration.has_value()) {
        if (appOptions.startTime.has_value() && !appOptions.endTime.has_value()) {
            auto shifted = Utils::checkedShiftTime(*appOptions.startTime, *appOptions.duration, false);
            if (!shifted) {
                return std::unexpected(ErrorCode::Error(shifted.error().code, "--duration: " + shifted.error().message));
            }
            appOptions.endTime = *shifted;
        } else if (!appOptions.startTime.has_value() && appOptions.endTime.has_value()) {
            auto shifted = Utils::checkedShiftTime(*appOptions.endTime, *appOptions.duration, true);
            if (!shifted) {
                return std::unexpected(ErrorCode::Error(shifted.error().code, "--duration: " + shifted.error().message));
            }
            appOptions.startTime = *shifted;
        } else if (!appOptions.startTime.has_value() && !appOptions.endTime.has_value()){
            return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, "Error: --duration requires either --start or --end to be specified."));
        } else {
            return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, "Error: --duration cannot be combined with both --start and --end."));
        }
    }

    return {};
}

Result<void> resolveInputSources(const CLI::App& app, CLIConfig::CLIOptions& appOptions) {
    // Logic Validation for input sources and mode compatibility
    if (app.count("--stats-interval") && !appOptions.streamMode) {
        std::cerr << "Warning: --stats-interval has no effect without --stream mode.\n";
    }

    bool stdinViaDash = (std::find(appOptions.filePaths.begin(), appOptions.filePaths.end(), "-") != appOptions.filePaths.end());

    if (stdinViaDash) {
        // If '-' is present in filePaths, set readFromStdin to true and remove '-'
        appOptions.readFromStdin = true;
        auto it = std::remove(appOptions.filePaths.begin(), appOptions.filePaths.end(), "-");
        appOptions.filePaths.erase(it, appOptions.filePaths.end());
    }

    if (appOptions.readFromStdin && !appOptions.filePaths.empty()) {
        return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, "Error: Cannot specify --stdin (or '-') and other file paths simultaneously."));
    }

    if (!appOptions.readFromStdin && appOptions.filePaths.empty()) {
        const bool stdinIsTerminal =
#if defined(_WIN32)
            _isatty(_fileno(stdin)) != 0;
#else
            ::isatty(STDIN_FILENO) != 0;
#endif
        if (!stdinIsTerminal) {
            appOptions.readFromStdin = true;
        } else {
            return std::unexpected(ErrorCode::Error(::Code::InvalidArgument,
                "No input files provided. Use '-' for stdin, specify file paths, or pipe data into the program."));
        }
    }

    if (appOptions.tailMode && appOptions.readFromStdin) {
        // If it was automatically set to readFromStdin, but tailMode is on, and no files were provided, we have an error.
        // But if the user explicitly provided --stdin and --tail, it's also an error.
        if (app.count("--stdin") || stdinViaDash) {
            return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, "Error: --tail mode is not compatible with --stdin."));
        } else {
            return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, "Error: --tail mode requires file paths and is not compatible with stdin."));
        }
    }

    return {};
}

Result<void> syncOptionsToSettings(const CLI::App& app, CLIConfig::CLIOptions& appOptions, LogAnalyzerSettings& settings) {
    // Sync appOptions to settings
    appOptions.parsePatternSpecified = app.count("--pattern") != 0;
    if (appOptions.parsePatternSpecified) {
        settings.lineParsePattern = appOptions.lineParsePattern;
    }

    if (app.count("--output")) {
        settings.exportSettings.outputPath = appOptions.outputPath;
    }
    
    if (app.count("--format")) {
        if (appOptions.outputFormat == "json") {
            settings.exportSettings.format = ExportFormat::JSON;
        } else if (appOptions.outputFormat == "csv") {
            settings.exportSettings.format = ExportFormat::CSV;
        } else if (appOptions.outputFormat == "ndjson") {
            settings.exportSettings.format = ExportFormat::NDJSON;
        } else if (appOptions.outputFormat == "xml") {
            settings.exportSettings.format = ExportFormat::XML;
        } else if (appOptions.outputFormat == "text") {
            settings.exportSettings.format = ExportFormat::PLAINTEXT;
        }
    }
    
    if (app.count("--sort-by")) {
        settings.exportSettings.sortBy = appOptions.sortBy;
    }
    if (app.count("--order")) {
        settings.exportSettings.sortOrder = appOptions.sortOrder;
    }
    if (app.count("--color")) {
        settings.exportSettings.useAnsiColors = appOptions.colorOption == CLIConfig::ColorOption::ALWAYS;
    }
    if (app.count("--text-format")) {
        settings.exportSettings.textFormatString = appOptions.textOutputFormat;
    }
    if (app.count("--include-summary")) {
        settings.exportSettings.includeSummary = appOptions.includeSummary;
    }
    if (app.count("--pretty")) {
        settings.exportSettings.jsonIndent = appOptions.prettyPrint ? 4 : -1;
    }
    if (app.count("--csv-sep")) {
        settings.exportSettings.separator = appOptions.csvSeparator;
    }

    // The configuration file may select the format, so validate both lists before choosing one.
    for (const auto& [name, fields] : {std::pair{"--csv-fields", &appOptions.csvFields},
                                       std::pair{"--json-fields", &appOptions.jsonFields}}) {
        for (const auto& field : *fields) {
            if (!ExportFieldMapping::fromName(CLIConfigHelpers::parseFieldAlias(field).first)) {
                return std::unexpected(ErrorCode::Error(::Code::InvalidCLIOption,
                    std::string("Invalid ") + name + " entry '" + field + "': field name cannot be empty."));
            }
        }
    }

    if (app.count("--on-parse-error")) {
        settings.parserErrorAction = appOptions.parserErrorAction;
    }
    
    if (app.count("--multiline-start-pattern")) {
        settings.logEntryStartPattern = appOptions.multilineStartPattern;
    }
    
    if (app.count("--max-multiline-buffer")) {
        settings.maxMultilineBufferSize = appOptions.maxMultilineBufferSize;
    }

    return {};
}

} // namespace

void CLIConfig::CLIOptions::applyTopMessagesCount(LogAnalyzerSettings& settings) const {
    if (!topMessagesCountSpecified) return;
    const auto count = std::to_string(topMessagesCount);
    for (auto& config : settings.statisticConfigs) {
        if (config.type == StatisticType::TOP_MESSAGES) {
            config.params.try_emplace("top_n", count);
        }
    }
}

// CLI Parsing
Result<std::pair<LogAnalyzerSettings, CLIConfig::CLIOptions>> CLIConfig::parseCLI(int argc, const char *const *argv) {
    if (argc <= 0) return {};

    LogAnalyzerSettings settings;
    CLIOptions appOptions;
    CLI::App app{"Log Analyzer Tool"};
    app.set_version_flag("--version", PROJECT_VERSION);
    app.footer(CLIConfigHelpers::usageExamples());

    app.add_option("--config", appOptions.configPath, "Read settings from a JSON configuration file");

    // Positional Arguments
    app.add_option("log_files", appOptions.filePaths, "Path to log files or '-' for stdin");

    // Filters
    app.add_option("--level", appOptions.filterLevels, "Filter by log level; repeat for multiple levels (e.g., --level ERROR --level WARNING)")
       ->transform(CLI::CheckedTransformer(Config::LogLevelMap, CLI::ignore_case));
       
    app.add_option("--min-level", appOptions.minLogLevel, "Filter entries with level greater than or equal to a specified level")
       ->transform(CLI::CheckedTransformer(Config::LogLevelMap, CLI::ignore_case));

    app.add_option("--max-level", appOptions.maxLogLevel, "Filter entries with level less than or equal to a specified level")
       ->transform(CLI::CheckedTransformer(Config::LogLevelMap, CLI::ignore_case));

    app.add_option("--keyword", appOptions.filterKeywords, "Filter messages containing specific text");
    app.add_option("--exclude-keyword", appOptions.excludeKeywords, "Exclude log entries containing a specific keyword");
       
    app.add_flag("--case-sensitive", appOptions.keywordCaseSensitive, "Make keyword and regex filters case-sensitive");
    
    app.add_option("--regex", appOptions.regexPatterns, "Filter messages using regex");
    app.add_option("--exclude-regex", appOptions.excludeRegexPatterns, "Filter out log entries matching a specific regular expression");

    app.add_option("--logic", appOptions.filterLogic, "Logic to combine keyword and regex inclusion filters (AND or OR)")
       ->transform(CLI::CheckedTransformer(Config::FilterLogicMap, CLI::ignore_case));

    app.add_option_function<std::string>("--start", [&](const std::string& tsStr) {
        auto parsedTime = Utils::parseTime(tsStr);
        if (!parsedTime) {
            throw CLI::ValidationError("--start", parsedTime.error().message);
        }
        appOptions.startTime = *parsedTime;
    }, "Start time filter (YYYY-MM-DD HH:MM:SS, ISO 8601, Unix timestamp, or relative like '1h ago')");

    app.add_option_function<std::string>("--end", [&](const std::string& tsStr) {
        auto parsedTime = Utils::parseTime(tsStr);
        if (!parsedTime) {
            throw CLI::ValidationError("--end", parsedTime.error().message);
        }
        appOptions.endTime = *parsedTime;
    }, "End time filter (YYYY-MM-DD HH:MM:SS, ISO 8601, Unix timestamp, or relative like '1h ago')");
    
    std::string durationStr;
    app.add_option("--duration", durationStr, "Duration for time filtering (e.g., '30m', '1h')");
    std::string sinceStr;
    app.add_option("--since", sinceStr, "Show entries from the last DURATION ago (e.g. 1h, 30m, 2d); shorthand for --start 'N ago'");

    // Sorting
    app.add_option("--sort-by", appOptions.sortBy, "Sort entries by field")
       ->transform(CLI::CheckedTransformer(Config::SortByMap, CLI::ignore_case))
       ->multi_option_policy(CLI::MultiOptionPolicy::TakeLast);
    
    app.add_option("--order", appOptions.sortOrder, "Sort order")
       ->transform(CLI::CheckedTransformer(Config::SortOrderMap, CLI::ignore_case))
       ->multi_option_policy(CLI::MultiOptionPolicy::TakeLast);

    // Input format
    app.add_option("--input-format", appOptions.inputFormat, "Input format (text by default, or json for one object per line)")
       ->transform(CLI::IsMember({"text", "json"}, CLI::ignore_case));
    app.add_option("--pattern", appOptions.lineParsePattern, "Custom regex for parsing log lines");
    app.add_option("--multiline-start-pattern", appOptions.multilineStartPattern, "Regex to identify the start of a multi-line log entry");
    
    // Human-readable max multiline buffer size
    std::string maxBufferStr;
    app.add_option("--max-multiline-buffer", maxBufferStr, "Max buffer size for multi-line entries (e.g. 10MB, 50KB, 1048576). Default: 10MB")
       ->check([](const std::string &str) -> std::string {
           if (Utils::parseHumanReadableSize(str)) return "";
           return "Invalid size format. Use numeric value optionally followed by B, KB, MB, GB, TB.";
       });

    app.add_option("--field-map", appOptions.fieldMaps, "Map regex capture group to a field (e.g., '1=timestamp:%Y-%m-%d %H:%M:%S')");

    app.add_option("--format", appOptions.outputFormat, "Output format (text, json, ndjson, csv, xml)")
       ->transform(CLI::IsMember({"text", "json", "ndjson", "csv", "xml"}, CLI::ignore_case));
    app.add_option("--output", appOptions.outputPath, "Redirect output to a file");
    app.add_option("--text-format", appOptions.textOutputFormat, "Custom format string for text output. Available: {timestamp}, {level}, {message}, {raw}, {id}, {sourceFile}, {lineNumber}, {threadId}, {module}, {host}, {customFields}, {custom.KEY}.")
       ->check([](const std::string &str) -> std::string {
           long open_braces = std::count(str.begin(), str.end(), '{');
           long close_braces = std::count(str.begin(), str.end(), '}');
           if (open_braces != close_braces) {
               return "Mismatched braces in format string.";
           }
           return "";
       });
    
    app.add_flag("--include-summary", appOptions.includeSummary, "Include summary in JSON output (default: true; pass --include-summary=false to omit)");
    app.add_flag("--pretty", appOptions.prettyPrint, "Pretty-print JSON output");

    app.add_option("--color", appOptions.colorOption, "Control output color (always, auto, never)")
       ->transform(CLI::CheckedTransformer(Config::ColorOptionMap, CLI::ignore_case));

    app.add_option("--csv-sep", appOptions.csvSeparator, "Custom separator for CSV output (defaults to ',')")
       ->check([](const std::string& value) -> std::string {
           if (value.size() != 1 || value[0] == '"' || value[0] == '\r' || value[0] == '\n' || value[0] == '\0') {
               return "Expected one character other than double quote, CR, LF or NUL.";
           }
           return "";
       });
    
    // CSV and JSON Fields
    app.add_option("--csv-fields", appOptions.csvFields, "Ordered list of fields for CSV output (e.g., 'timestamp as Time, level, message'; custom.KEY for a custom field)")
       ->delimiter(',')
       ->each([](const std::string& f_raw) { // Throws on error
           std::string f = f_raw;
           CLIConfigHelpers::trimInPlace(f);
           if (f.empty()) {
               throw CLI::ValidationError("Invalid --csv-fields: list contains an empty element.");
           }
           auto parsed = CLIConfigHelpers::parseFieldAlias(f);
           if (parsed.first.empty()) {
                throw CLI::ValidationError("Invalid --csv-fields entry: field '" + f_raw + "' has an empty name in an alias expression.");
           }
       });
    app.add_option("--json-fields", appOptions.jsonFields, "Ordered list of fields for JSON and NDJSON output (e.g., 'timestamp as time, level as severity, message'; custom.KEY for a custom field)")
       ->delimiter(',')
       ->each([](const std::string& f_raw) { // Throws on error
           std::string f = f_raw;
           CLIConfigHelpers::trimInPlace(f);
           if (f.empty()) {
               throw CLI::ValidationError("Invalid --json-fields: list contains an empty element.");
           }
           auto parsed = CLIConfigHelpers::parseFieldAlias(f);
           if (parsed.first.empty()) {
                throw CLI::ValidationError("Invalid --json-fields entry: field '" + f_raw + "' has an empty name in an alias expression.");
           }
       });

    // Analysis Options
    app.add_flag("--stdin", appOptions.readFromStdin, "Read log entries from standard input (stdin) if no file paths are provided.");
    
    app.add_option("--stats", appOptions.enabledStatistics, "Enable statistics collectors (e.g., unique_messages, 'type=TOP_MESSAGES,top_n=5')");
    // Delimiter removed to support complex strings with commas.
    // Multiple stats should be provided via multiple --stats flags.

    app.add_option("--stats-output", appOptions.statsOutputPath, "Write statistics JSON to this file instead of stderr");

    app.add_option("--dedup-field", appOptions.dedupField, "Keep only the first entry per unique value of FIELD. Standard fields: level, message, source (alias: source_file), id, lineNumber (alias: line_number, line), threadId (alias: thread_id, tid), module, host, timestamp (alias: time). Any other name is treated as a custom field key.");
    app.add_flag("--dedup-keep-last", appOptions.dedupKeepLast, "With --dedup-field, keep the last entry per unique value instead of the first (batch mode only; ignored with --stream).");
    app.add_flag("--exit-code", appOptions.exitCodeMode, "Exit with status 0 if at least one entry matched, 1 if none (grep-style, for scripting). Errors still exit non-zero.");

    const auto positiveSize = decimalInteger(std::size_t{1});
    const auto positiveInt = decimalInteger(1);

    app.add_option("--stats-interval", appOptions.statsInterval, "In stream mode: emit a partial stats report every N matching entries (N must be > 0)")
       ->transform(positiveSize);

    app.add_option("--top-n", appOptions.topMessagesCount, "Number of top messages to show for top_messages statistic (Deprecated: use --stats \"type=TOP_MESSAGES,top_n=X\")")
       ->transform(positiveInt);

    app.add_flag("--stream", appOptions.streamMode, "Enable streaming mode for large files");

    // Custom Level Mapping
    app.add_option_function<std::vector<std::string>>("--map-level", [&](const std::vector<std::string>& val){
        for(const auto& s : val) {
            auto pos = s.find('=');
            if(pos == std::string::npos) throw CLI::ValidationError("Invalid KEY=VALUE format for --map-level");
            std::string from = s.substr(0, pos);
            std::string to = s.substr(pos + 1);
            CLIConfigHelpers::trimInPlace(from);
            CLIConfigHelpers::trimInPlace(to);
            if (from.empty() || to.empty()) {
                throw CLI::ValidationError("Invalid KEY=VALUE format for --map-level");
            }
            std::string toUpper = to;
            std::transform(toUpper.begin(), toUpper.end(), toUpper.begin(), [](unsigned char c) {
                return static_cast<char>(std::toupper(c));
            });
            
            if(Config::LogLevelMap.count(toUpper)) {
                settings.customLogLevelMappings[from] = Config::LogLevelMap.at(toUpper);
            } else {
                throw CLI::ValidationError("Invalid log level in --map-level: " + to);
            }
        }
    }, "Map custom log levels (KEY=LEVEL)");

    // Stats (Legacy options)
    int statsWindowSec = 0;
    app.add_option("--stats-window", statsWindowSec, "Count log entries in time buckets of the given size in seconds (Deprecated)")
       ->transform(positiveInt);
    
    int gapDurationMs = 0;
    app.add_option("--find-gaps", gapDurationMs, "Find time gaps longer than X ms (Deprecated)")
       ->transform(positiveInt);

    // New options from Iteration 7 Design
    app.add_option("--on-parse-error", appOptions.parserErrorAction, "Action on parse error: skip/ignore, warn/log (default), or fail/throw")
       ->transform(CLI::CheckedTransformer(Config::ParserErrorActionMap, CLI::ignore_case));

    app.add_flag("--tail", appOptions.tailMode, "Not implemented; use 'tail -F FILE | logAnalyzer - --stream'");
    int tailIntervalMs = 1000;
    app.add_option("--tail-interval", tailIntervalMs, "Reserved for tail mode (not implemented)")
       ->transform(positiveInt);

    app.add_option("--expression", appOptions.complexFilterExpression, "Complex filter expression");

    app.add_option("--limit", appOptions.limit, "Stop after N matching entries")
       ->transform(positiveSize);
    app.add_option("--offset", appOptions.offset, "Skip first N matching entries")
       ->transform(decimalInteger(std::size_t{0}));
    app.add_flag("--count", appOptions.countOnly, "Print only the count of matching entries, then exit");

    static constexpr auto emptyValue = "Value cannot be empty.";
    for (auto* option : app.get_options()) {
        if (!option->get_positional() && option->get_expected_min() > 0) {
            // Only the positional file list may consume more than one argument per use.
            option->allow_extra_args(false);
            option->check([](const std::string& value) { return value.empty() ? emptyValue : ""; });
        }
    }

    try {
        std::vector<std::string> args(argv + 1, argv + argc);
        bool positionalOnly = false;
        for (std::size_t i = 0; i < args.size(); ++i) {
            const std::string_view arg(args[i]);
            std::size_t start = 0;
            if (arg == "--") positionalOnly = true;
            if (!positionalOnly && arg.starts_with("--")) {
                const auto eq = arg.find('=');
                const auto name = arg.substr(0, eq);
                const auto* option = app.get_option_no_throw(std::string(name));
                if (!option) continue;
                if (eq == std::string_view::npos) {
                    i += option->get_expected_min();
                    if (i >= args.size()) break;
                } else {
                    // CLI11 treats --name= as --name and would consume the next argument.
                    start = eq + 1;
                    if (start == arg.size()) throw CLI::ValidationError(option->get_name(), emptyValue);
                }
                if (option->get_expected_min() == 0 || option->get_delimiter() == ',') continue;
            }

            // CLI11 decodes bracketed lists before validation. Doubling each byte escapes one literal value.
            const auto value = std::string_view(args[i]).substr(start);
            if (value.starts_with('[') && value.ends_with(']')) {
                std::string literal = args[i].substr(0, start);
                for (char c : value) literal.append(2, c);
                args[i] = std::move(literal);
            }
        }
        app.name(argv[0]);
        std::reverse(args.begin(), args.end());
        app.parse(std::move(args));
    } catch (const CLI::CallForHelp &e) {
        appOptions.exitAfterParse = true;
        std::cout << app.help() << '\n';
        return std::make_pair(settings, appOptions);
    } catch (const CLI::CallForVersion &e) {
        appOptions.exitAfterParse = true;
        std::cout << app.version() << '\n';
        return std::make_pair(settings, appOptions);
    } catch (const CLI::Error &e) {
        // Refined error handling could inspect 'e' more here if needed
        std::stringstream ss;
        app.exit(e, ss, ss);
        return std::unexpected(ErrorCode::Error(::Code::InvalidCLIOption, ss.str()));
    }

    if (appOptions.inputFormat == "json") {
        for (const auto* option : {"--pattern", "--field-map", "--multiline-start-pattern"}) {
            if (app.count(option)) {
                return std::unexpected(ErrorCode::Error(::Code::InvalidCLIOption,
                    std::string(option) + " cannot be used with --input-format json."));
            }
        }
    }

    appOptions.topMessagesCountSpecified = app.count("--top-n") != 0;
    if (appOptions.topMessagesCountSpecified) {
        std::cerr << "Warning: --top-n is deprecated. Please use --stats \"type=TOP_MESSAGES,top_n="
                  << appOptions.topMessagesCount << "\" instead." << '\n';
    }

    // Parse --max-multiline-buffer
    if (!maxBufferStr.empty()) {
        auto sizeRes = Utils::parseHumanReadableSize(maxBufferStr);
        if (sizeRes) {
            appOptions.maxMultilineBufferSize = *sizeRes;
        } else {
            // Should be caught by check(), but just in case
            return std::unexpected(sizeRes.error());
        }
    }

    // Process field maps from CLI options
    auto parsedFieldMapsResult = ConfigUtils::parseFieldMappingStrings(appOptions.fieldMaps);
    if (!parsedFieldMapsResult) {
        return std::unexpected(parsedFieldMapsResult.error());
    }
    settings.fieldMappings = *parsedFieldMapsResult;

    if (auto res = applyStatisticsOptions(appOptions, settings, statsWindowSec, gapDurationMs); !res) {
        return std::unexpected(res.error());
    }

    if (auto res = applyTimeRangeOptions(appOptions, sinceStr, durationStr); !res) {
        return std::unexpected(res.error());
    }

    if(appOptions.tailMode) appOptions.tailInterval = std::chrono::milliseconds(tailIntervalMs);

    if (auto res = resolveInputSources(app, appOptions); !res) {
        return std::unexpected(res.error());
    }

    if (auto res = syncOptionsToSettings(app, appOptions, settings); !res) {
        return std::unexpected(res.error());
    }

    return std::make_pair(settings, appOptions);
}
