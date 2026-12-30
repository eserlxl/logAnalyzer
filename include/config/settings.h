// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef LOG_ANALYZER_SETTINGS_H
#define LOG_ANALYZER_SETTINGS_H

#include "core/log/types.h"
#include "filter/core.h"
#include "export/core.h"
#include "stats/core.h"
#include <algorithm>
#include <string>
#include <vector>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <expected>
#include "core/CaseInsensitiveLess.h"
#include <filesystem>


constexpr std::string_view DEFAULT_LOG_REGEX_PATTERN_INTERNAL = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): (.*)$)";

namespace config_keys {
    constexpr std::string_view TOP_N = "top_n";
    constexpr std::string_view TARGET_FIELD = "target_field";
    constexpr std::string_view CUSTOM_FIELD_KEY = "custom_field_key";
} // namespace config_keys

struct LogAnalyzerSettings {
    // The regex pattern used to parse individual log lines.
    std::string lineParsePattern;
    // Library opt-in for other layouts when the built-in pattern misses.
    bool recognizeFormats = false;
    // Mappings from regex capture groups to LogEntry fields.
    // Constructors initialize these with default mappings (timestamp, level, message).
    // For custom patterns, users are expected to provide explicit mappings or modify these defaults for correct parsing.
    // If fieldMappings is empty, LogAnalyzer may not be able to parse log entries correctly.
    std::vector<FieldMapping> fieldMappings;
    // Custom mappings for log level strings (e.g., "WARN" -> LogLevel::WARNING).
    std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> customLogLevelMappings;

    // Optional regex pattern to identify the start of a new log entry, enabling multi-line parsing.
    // If set, the parser will buffer lines until a new start pattern is encountered or EOF.
    std::optional<std::string> logEntryStartPattern;

    // The maximum buffer size in bytes for a single multi-line log entry.
    std::optional<size_t> maxMultilineBufferSize;

    // Defines whether log parsing should be case-sensitive. Applies to regex patterns.
    std::optional<bool> caseSensitiveParsing; 

    // Filter rules
    std::vector<filter::FilterRule> filterRules;
    
    // Advanced filtering expression applied alongside filterRules.
    std::optional<filter::FilterExpression> rootFilterExpression;

    // Export settings
    ExportSettings exportSettings;

    // Action on parse error
    std::optional<ParserErrorAction> parserErrorAction;

    // Statistics configuration
    std::vector<StatisticConfig> statisticConfigs;

    // Schema versioning
    std::string version = "1.0";

    // JSON serialization/deserialization methods
    static std::expected<LogAnalyzerSettings, std::vector<std::string>> fromJson(const std::string& jsonContent);
    // Append canonical paths to loadedFiles so callers can protect every input from overwrites.
    // unsetVariables gets the names of the environment variables that a value uses and that are not set.
    static std::expected<LogAnalyzerSettings, std::vector<std::string>> fromFile(
        const std::filesystem::path& filePath,
        bool expandEnv = true,
        std::vector<std::string>* loadedFiles = nullptr,
        std::set<std::string>* unsetVariables = nullptr);
    std::string toJson() const;
    std::vector<std::string> validate() const;

    /**
     * Merges settings from 'other' into this object.
     * Scalar values that are set in 'other' overwrite the current ones, but a pattern or a list of
     * mappings equal to the built-in one leaves the current one, and the version is ignored.
     * Mappings and custom levels are updated, filter rules and statistics are appended, and a list of
     * export fields replaces the current one.
     */
    void merge(const LogAnalyzerSettings& other);

    /**
     * Returns a LogAnalyzerSettings object initialized with the project's standard defaults.
     */
    static LogAnalyzerSettings createDefault();

    // Setters that can be chained
    LogAnalyzerSettings& setLineParsePattern(std::string p) { lineParsePattern = std::move(p); return *this; }
    LogAnalyzerSettings& setCaseSensitiveParsing(bool b) { caseSensitiveParsing = b; return *this; }
    LogAnalyzerSettings& setLogEntryStartPattern(std::optional<std::string> p) {
        if (p && p->empty()) {
            logEntryStartPattern = std::nullopt;
        } else {
            logEntryStartPattern = std::move(p);
        }
        return *this;
    }
    LogAnalyzerSettings& addFieldMapping(LogEntryField f, int gi, const std::string& fmt = "") {
        return replaceFieldMapping(f, gi, fmt);
    }
    LogAnalyzerSettings& addFieldMapping(const std::string& customFieldName, int gi, const std::string& fmt = "") {
        if (customFieldName.empty()) return *this; // Validation: customFieldName cannot be empty
        return replaceFieldMapping(customFieldName, gi, fmt);
    }
    LogAnalyzerSettings& clearFieldMappings() { fieldMappings.clear(); return *this; }
    LogAnalyzerSettings& addCustomLogLevelMapping(std::string s, LogLevel l) { 
        customLogLevelMappings[s] = l; return *this; 
    }
    LogAnalyzerSettings& clearCustomLogLevelMappings() { customLogLevelMappings.clear(); return *this; }
    LogAnalyzerSettings& addFilterRule(filter::FilterRule r) { filterRules.push_back(std::move(r)); return *this; }
    LogAnalyzerSettings& clearFilterRules() { filterRules.clear(); return *this; }
    LogAnalyzerSettings& setExportSettings(ExportSettings es) { exportSettings = std::move(es); return *this; }
    LogAnalyzerSettings& setExportPath(std::string p) { exportSettings.outputPath = std::move(p); return *this; }
    LogAnalyzerSettings& setExportFormat(ExportFormat f) { exportSettings.format = f; return *this; }
    LogAnalyzerSettings& setExportFieldsToExport(std::vector<ExportFieldMapping> fields) { exportSettings.fieldsToExport = std::move(fields); return *this; }
    LogAnalyzerSettings& addStatisticConfig(StatisticConfig sc) { statisticConfigs.push_back(std::move(sc)); return *this; }
    LogAnalyzerSettings& clearStatisticConfigs() { statisticConfigs.clear(); return *this; }

private: // Helper for consistency
    static std::expected<LogAnalyzerSettings, std::vector<std::string>> settingsFromJson(const nlohmann::json& j);
    std::vector<std::string> validateValues(bool checkGroupCount, const std::vector<size_t>& ruleIndices) const;

    LogAnalyzerSettings& replaceFieldMapping(std::variant<LogEntryField, std::string> field, int groupIndex, const std::string& format);

    // Helper to initialize default field mappings.
    void initializeDefaultFieldMappings() {
        fieldMappings.emplace_back(LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), std::vector<std::string>{"%Y-%m-%d %H:%M:%S"});
        fieldMappings.emplace_back(LogEntryField::LEVEL, std::make_optional<size_t>(2));
        fieldMappings.emplace_back(LogEntryField::MESSAGE, std::make_optional<size_t>(3));
    }

public:
    // Default constructor: Initializes with default pattern and corresponding default field mappings.
    LogAnalyzerSettings() 
        : lineParsePattern(DEFAULT_LOG_REGEX_PATTERN_INTERNAL) 
    {
        initializeDefaultFieldMappings(); 
    }
    
    // Constructor for custom patterns.
    // If 'pattern' matches DEFAULT_LOG_REGEX_PATTERN_INTERNAL, it will also initialize default field mappings.
    // Otherwise, fieldMappings will remain empty, expecting the user to provide custom mappings.
    explicit LogAnalyzerSettings(std::string pattern)
        : lineParsePattern(std::move(pattern))
    {
        if (lineParsePattern == DEFAULT_LOG_REGEX_PATTERN_INTERNAL) {
            initializeDefaultFieldMappings();
        }
    }
};
#endif // LOG_ANALYZER_SETTINGS_H
