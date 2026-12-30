// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "config/cli.h"
#include "config/cli_helpers.h"
#include "config/common_types.h"
#include "config/utils.h"
#include "utils/core.h"
#include "core/error.h"
#include "core/CaseInsensitiveLess.h"
#include "filter/condition.h"
#include "stats/core.h"
#include "utils/version.h"
#include <CLI/CLI.hpp>
#include <charconv>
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

// CLI11 describes the choices of a transformer by the numbers behind the names.
template <typename Choices>
CLI::Validator oneOf(const Choices& choices) {
    const auto names = CLI::IsMember(choices).get_description();
    return CLI::Validator([transform = CLI::CheckedTransformer(choices, CLI::ignore_case), names](std::string& value) {
        return transform(value).empty() ? std::string{} : value + " not in " + names;
    }, names);
}

void addTimeBound(CLI::App& app, const char* name,
                  std::optional<std::chrono::system_clock::time_point>& bound, const std::string& label) {
    app.add_option_function<std::string>(name, [name, &bound](const std::string& text) {
        auto time = Utils::parseTime(text);
        if (!time) throw CLI::ValidationError(name, time.error().message);
        bound = *time;
    }, label + " time filter (YYYY-MM-DD HH:MM:SS, ISO 8601, Unix timestamp, or relative like '1h ago')");
}

void addFieldList(CLI::App& app, const char* name, std::vector<std::string>& fields,
                  const std::string& description) {
    app.add_option(name, fields, description)->delimiter(',')->each([name](const std::string& raw) {
        if (!CLIConfigHelpers::parseFieldAlias(raw).first.empty()) return;

        std::string field = raw;
        CLIConfigHelpers::trimInPlace(field);
        const auto message = std::string("Invalid ") + name;
        if (field.empty()) {
            throw CLI::ValidationError(message + ": list contains an empty element.");
        }
        throw CLI::ValidationError(message + " entry: field '" + raw +
                                   "' has an empty name in an alias expression.");
    });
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
    }
    
    if (gapDurationMs > 0) {
        StatisticConfig sc;
        sc.type = StatisticType::FIND_GAPS;
        sc.params["threshold_ms"] = std::to_string(gapDurationMs);
        settings.statisticConfigs.push_back(sc);
    }

    return {};
}

Result<void> applyTimeRangeOptions(CLIConfig::CLIOptions& appOptions,
                                   const std::string& sinceStr, const std::string& durationStr) {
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

    if (durationStr.empty()) return {};
    auto duration = Utils::parseDuration(durationStr, false);
    if (!duration) {
        return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, "--duration: " + duration.error().message));
    }
    if (!appOptions.startTime && !appOptions.endTime) {
        return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, "Error: --duration needs --start, --since or --end."));
    }
    if (appOptions.startTime && appOptions.endTime) {
        return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, "Error: --duration cannot be combined with --end and a start (--start or --since)."));
    }

    const bool backwards = appOptions.endTime.has_value();
    const auto anchor = backwards ? *appOptions.endTime : *appOptions.startTime;
    auto shifted = Utils::checkedShiftTime(anchor, *duration, backwards);
    if (!shifted) {
        return std::unexpected(ErrorCode::Error(shifted.error().code, "--duration: " + shifted.error().message));
    }
    if (backwards) {
        appOptions.startTime = *shifted;
    } else {
        appOptions.endTime = *shifted;
    }
    return {};
}

Result<void> resolveInputSources(const CLI::App& app, CLIConfig::CLIOptions& appOptions) {
    // Logic Validation for input sources and mode compatibility
    if (app.count("--stats-interval") && !appOptions.streamMode) {
        std::cerr << "Warning: --stats-interval has no effect without --stream mode.\n";
    }

    const bool stdinViaDash = std::erase(appOptions.filePaths, "-") != 0;
    if (stdinViaDash) appOptions.readFromStdin = true;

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
    settings.recognizeFormats = appOptions.inputFormat == "auto" && !appOptions.parsePatternSpecified && appOptions.fieldMaps.empty();
    if (appOptions.parsePatternSpecified) {
        settings.lineParsePattern = appOptions.lineParsePattern;
    }

    if (app.count("--output")) {
        settings.exportSettings.outputPath = appOptions.outputPath;
    }
    
    if (app.count("--format")) {
        settings.exportSettings.format = Utils::stringToExportFormat(appOptions.outputFormat);
    }

    if (app.count("--sort-by")) {
        settings.exportSettings.sortBy = appOptions.sortBy;
        settings.exportSettings.customSortField = appOptions.customSortField;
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
       ->type_name("TEXT")
       ->transform(oneOf(Config::logLevelMap()));
       
    app.add_option("--min-level", appOptions.minLogLevel, "Filter entries with level greater than or equal to a specified level")
       ->type_name("TEXT")
       ->transform(oneOf(Config::logLevelMap()));

    app.add_option("--max-level", appOptions.maxLogLevel, "Filter entries with level less than or equal to a specified level")
       ->type_name("TEXT")
       ->transform(oneOf(Config::logLevelMap()));

    app.add_option("--keyword", appOptions.filterKeywords, "Filter messages containing specific text");
    app.add_option("--exclude-keyword", appOptions.excludeKeywords, "Exclude log entries containing a specific keyword");
       
    app.add_flag("--case-sensitive", appOptions.keywordCaseSensitive, "Make keyword and regex filters case-sensitive");
    
    app.add_option("--regex", appOptions.regexPatterns, "Filter messages using regex");
    app.add_option("--exclude-regex", appOptions.excludeRegexPatterns, "Filter out log entries matching a specific regular expression");

    app.add_option("--logic", appOptions.filterLogic, "Logic to combine keyword and regex inclusion filters (AND or OR)")
       ->type_name("TEXT")
       ->transform(oneOf(Config::filterLogicMap()));

    addTimeBound(app, "--start", appOptions.startTime, "Start");
    addTimeBound(app, "--end", appOptions.endTime, "End");

    std::string durationStr;
    app.add_option("--duration", durationStr, "Window length (us, ms, s, m, h, d, w) from --start or --since, or back from --end");
    std::string sinceStr;
    app.add_option("--since", sinceStr, "Set the start time to DURATION ago (us, ms, s, m, h, d, w)");

    // Sorting
    static const CLI::Validator standardSort = oneOf(Config::sortByMap());
    static const CLI::Validator sortField([](std::string& name) {
        if (!ExportSettings::customSortKey(name).empty()) return std::string{};
        const auto error = standardSort(name);
        return error.empty() ? error : error + " or custom.KEY";
    }, standardSort.get_description());
    const auto* sortOption = app.add_option("--sort-by", "Sort entries by a standard field or custom.KEY")
       ->type_name("TEXT")
       ->transform(sortField)
       ->multi_option_policy(CLI::MultiOptionPolicy::TakeLast);
    
    app.add_option("--order", appOptions.sortOrder, "Sort order")
       ->type_name("TEXT")
       ->transform(oneOf(Config::sortOrderMap()))
       ->multi_option_policy(CLI::MultiOptionPolicy::TakeLast);

    // Input format
    app.add_option("--input-format", appOptions.inputFormat, "Input format (auto by default, text for one pattern, json for one object per line)")
       ->transform(CLI::IsMember({"auto", "text", "json"}, CLI::ignore_case));
    app.add_option("--pattern", appOptions.lineParsePattern, "Custom regex that matches the whole log line");
    app.add_option("--multiline-start-pattern", appOptions.multilineStartPattern, "Regex to identify the start of a multi-line log entry");
    
    // Validate before the generic empty-value check, and keep the parsed size.
    auto maxBufferSize = appOptions.maxMultilineBufferSize;
    app.add_option("--max-multiline-buffer", "Max buffer size for multi-line entries (e.g. 10MB, 50KB, 1048576). Default: 10MB")
       ->type_name("TEXT")
       ->each([&maxBufferSize](const std::string& text) {
           auto size = Utils::parseHumanReadableSize(text);
           if (!size) {
               throw CLI::ValidationError("Invalid size format. Use numeric value optionally followed by B, KB, MB, GB, TB.");
           }
           maxBufferSize = *size;
       });

    app.add_option("--field-map", appOptions.fieldMaps, "Map a regex capture group, or a key of JSON input, to a field (e.g., '1=timestamp:%Y-%m-%d %H:%M:%S' or 'log=message')");

    std::vector<const char*> formats{"text", "json", "ndjson", "csv", "xml"};
    std::string formatNames;
    for (const auto* format : formats) {
        if (!formatNames.empty()) formatNames += ", ";
        formatNames += format;
    }
    app.add_option("--format", appOptions.outputFormat, "Output format (" + formatNames + ")")
       ->transform(CLI::IsMember(std::move(formats), CLI::ignore_case));
    app.add_option("--output", appOptions.outputPath, "Redirect output to a file");
    app.add_option("--text-format", appOptions.textOutputFormat, "Custom format string for text output. Available: {timestamp}, {timestamp:FORMAT}, {level}, {message}, {raw}, {id}, {sourceFile}, {lineNumber}, {threadId}, {module}, {host}, {customFields}, {custom.KEY}.")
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

    app.add_option("--color", appOptions.colorOption,
        "Color the level: always, never or auto (default: on a terminal, unless NO_COLOR has a value). On a terminal, always "
        "also shows the colors of the log in text and CSV, which otherwise appear as codes like ^[[31m.")
       ->type_name("TEXT")
       ->transform(oneOf(Config::colorOptionMap()));

    app.add_option("--csv-sep", appOptions.csvSeparator, "Custom separator for CSV output (defaults to ',')")
       ->check([](const std::string& value) -> std::string {
           if (value.size() != 1 || value[0] == '"' || value[0] == '\r' || value[0] == '\n' || value[0] == '\0') {
               return "Expected one character other than double quote, CR, LF or NUL.";
           }
           return "";
       });
    
    // CSV and JSON Fields
    addFieldList(app, "--csv-fields", appOptions.csvFields,
                 "Ordered list of fields for CSV output (e.g., 'timestamp as Time, level, message'; custom.KEY for a custom field)");
    addFieldList(app, "--json-fields", appOptions.jsonFields,
                 "List of fields for JSON, NDJSON and XML output; JSON and NDJSON sort keys by name (e.g., 'timestamp as time, level as severity, message'; custom.KEY for a custom field)");

    // Analysis Options
    app.add_flag("--stdin", appOptions.readFromStdin, "Read log entries from standard input (stdin) if no file paths are provided.");
    
    app.add_option("--stats", appOptions.enabledStatistics, "Enable statistics collectors (e.g., unique_messages, 'type=TOP_MESSAGES,top_n=5')");
    // Delimiter removed to support complex strings with commas.
    // Multiple stats should be provided via multiple --stats flags.

    app.add_option("--stats-output", appOptions.statsOutputPath, "Write only final JSON reports to this file (- for stdout)");

    app.add_option_function<std::string>("--dedup-field", [&](const std::string& field) {
        if (appOptions.dedupField.empty()) appOptions.dedupField = field;
        else appOptions.additionalDedupFields.push_back(field);
    }, "Keep the first entry per key. Repeat to combine fields. Standard names ignore case and include "
       "level, message, source (source_file, sourceFile), id, lineNumber (line_number, line), "
       "threadId (thread_id, thread, tid), module, host and timestamp (time). Other names are case-sensitive "
       "custom keys. Use custom.sourceFile for sourceFile= in a message.")
       ->trigger_on_parse();
    app.add_flag("--dedup-keep-last", appOptions.dedupKeepLast, "With --dedup-field, keep the last entry per key (batch mode only; ignored with --stream).");
    app.add_flag("--exit-code", appOptions.exitCodeMode, "Exit with status 0 if the result has an entry, 1 if it has none, 2 after an error (as grep does, for scripting).");

    const auto positiveSize = decimalInteger(std::size_t{1});
    const auto positiveInt = decimalInteger(1);

    app.add_option("--stats-interval", appOptions.statsInterval,
        "With --stream, send cumulative reports to stderr every N results after deduplication and pagination, "
        "even with --count. With --last, reports wait for EOF.")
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
            if (to.empty() || (from.empty() && pos != 0)) {
                throw CLI::ValidationError("Invalid KEY=VALUE format for --map-level");
            }
            if (const auto it = Config::logLevelMap().find(to); it != Config::logLevelMap().end()) {
                settings.customLogLevelMappings[from] = it->second;
            } else {
                throw CLI::ValidationError("Invalid log level in --map-level: " + to);
            }
        }
    }, "Map custom log levels (KEY=LEVEL); =LEVEL is for entries without a level");

    // Stats (Legacy options)
    int statsWindowSec = 0;
    app.add_option("--stats-window", statsWindowSec, "Count log entries in time buckets of the given size in seconds (Deprecated)")
       ->transform(positiveInt);
    
    int gapDurationMs = 0;
    app.add_option("--find-gaps", gapDurationMs, "Find time gaps longer than X ms (Deprecated)")
       ->transform(positiveInt);

    app.add_option("--on-parse-error", appOptions.parserErrorAction, "Action on parse error: skip/ignore, warn/log (default), or fail/throw")
       ->type_name("TEXT")
       ->transform(oneOf(Config::parserErrorActionMap()));

    app.add_flag("--tail", appOptions.tailMode, "Not implemented; use 'tail -F FILE | logAnalyzer - --stream'");
    int tailIntervalMs = 1000;
    app.add_option("--tail-interval", tailIntervalMs, "Reserved for tail mode (not implemented)")
       ->transform(positiveInt);

    app.add_option("--expression", appOptions.complexFilterExpression, "Complex filter expression");

    app.add_option("--limit", appOptions.limit, "Keep the first N matching entries. Only --stream stops reading after them")
       ->transform(positiveSize);
    app.add_option("--offset", appOptions.offset, "Skip first N matching entries")
       ->transform(decimalInteger(std::size_t{0}));
    app.add_option("--last", appOptions.last, "Keep the last N matching entries in order")
       ->transform(positiveSize)
       ->excludes("--limit", "--offset");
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
                if (option->get_expected_min() == 0) continue;
                if (option->get_delimiter() == ',') {
                    // CLI11 drops a list without a name and would consume the next argument.
                    auto list = std::string_view(args[i]).substr(start);
                    if (list.starts_with('[') && list.ends_with(']')) list = list.substr(1, list.size() - 2);
                    if (list.find_first_not_of(", \t\n\v\f\r") == std::string_view::npos) {
                        throw CLI::ValidationError(option->get_name(), emptyValue);
                    }
                    continue;
                }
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
        if (sortOption->count()) {
            appOptions.customSortField = ExportSettings::customSortKey(sortOption->results().back());
            if (appOptions.customSortField.empty()) appOptions.sortBy = sortOption->as<filter::SortBy>();
        }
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
        for (const auto* option : {"--pattern", "--multiline-start-pattern"}) {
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

    appOptions.maxMultilineBufferSize = maxBufferSize;

    // Process field maps from CLI options
    auto parsedFieldMapsResult = ConfigUtils::parseFieldMappingStrings(appOptions.fieldMaps, appOptions.inputFormat == "json");
    if (!parsedFieldMapsResult) {
        return std::unexpected(parsedFieldMapsResult.error());
    }
    if (!parsedFieldMapsResult->empty()) settings.fieldMappings = *parsedFieldMapsResult;

    if (auto res = applyStatisticsOptions(appOptions, settings, statsWindowSec, gapDurationMs); !res) {
        return std::unexpected(res.error());
    }

    if (auto res = applyTimeRangeOptions(appOptions, sinceStr, durationStr); !res) {
        return std::unexpected(res.error());
    }
    if (appOptions.startTime && appOptions.endTime && *appOptions.startTime >= *appOptions.endTime) {
        std::cerr << "Warning: No entry can match: the time range does not start before its end.\n";
    }
    if (appOptions.minLogLevel && appOptions.maxLogLevel &&
        !(filter::detail::compareLogLevel(*appOptions.minLogLevel, *appOptions.maxLogLevel) <= 0)) {
        std::cerr << "Warning: No entry can match: no level lies between --min-level and --max-level.\n";
    }

    if (auto res = resolveInputSources(app, appOptions); !res) {
        return std::unexpected(res.error());
    }

    if (auto res = syncOptionsToSettings(app, appOptions, settings); !res) {
        return std::unexpected(res.error());
    }

    return std::make_pair(settings, appOptions);
}
