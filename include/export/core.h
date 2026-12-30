// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include <algorithm>
#include <nlohmann/json.hpp>
#include "core/log/types.h"
#include "utils/core.h"
#include <iostream>
#include <vector>
#include <string>
#include <string_view>
#include <utility>
#include <optional>
#include <variant>
#include <stdexcept>

// Enum for different export formats
enum class ExportFormat {
    PLAINTEXT,
    JSON,
    NDJSON,
    CSV,
    XML,
    UNKNOWN // Default for unrecognized formats
};

enum class LogControls { Keep, Show, ShowExceptColors };

// Forward declarations to break include cycles
namespace filter { enum class SortBy : uint8_t; }
namespace filter { enum class SortOrder : uint8_t; }


// Custom exception for export errors
class ExportException : public std::runtime_error {
public:
    explicit ExportException(const std::string& message) : std::runtime_error(message) {}
};

// Struct to define a mapping from a LogEntryField to an exported column header
struct ExportFieldMapping {
    std::variant<LogEntryField, std::string> field = LogEntryField::UNKNOWN; // The field from LogEntry to export
    std::string prefixedName; // Only explicit field lists allow a fallback. Discovered keys are literal.
    std::string customHeader; // Optional: custom header name for the exported field
    std::optional<std::string> datetimeFormat; // Optional: format string for datetime fields

    ExportFieldMapping() = default;
    ExportFieldMapping(LogEntryField f, std::string header = "", std::optional<std::string> dtFormat = std::nullopt)
        : field(f), customHeader(std::move(header)), datetimeFormat(std::move(dtFormat)) {}
    ExportFieldMapping(std::string f, std::string header = "", std::optional<std::string> dtFormat = std::nullopt)
        : field(std::move(f)), customHeader(std::move(header)), datetimeFormat(std::move(dtFormat)) {}

    static ErrorCode::Result<ExportFieldMapping> fromName(const std::string& name,
                                                        const std::string& header = "");
    const std::string& matchingPrefixedName() const;
};

// JSON conversion for ExportFieldMapping
void to_json(nlohmann::json& j, const ExportFieldMapping& efm);
void from_json(const nlohmann::json& j, ExportFieldMapping& efm);

struct ExportSettings {
    std::optional<std::string> outputPath; 
    std::optional<ExportFormat> format;
    std::vector<ExportFieldMapping> fieldsToExport; // If empty, export all available fields (or specific logic)
    std::optional<bool> includeHeader; 
    std::optional<int> jsonIndent; 
    std::optional<char> separator; 
    std::optional<std::string> textFormatString; 
    std::optional<bool> useAnsiColors; 
    std::optional<filter::SortBy> sortBy;
    std::string customSortField;
    std::optional<filter::SortOrder> sortOrder;
    std::optional<bool> includeSummary;
    LogControls logControls = LogControls::Keep;
    bool keepRecognizedText = false; // Write the lines of recognized text layouts as they are.

    // Constructor to provide sane defaults for common use cases.
    ExportSettings() = default; 

    // Merge another settings object into this one
    void merge(const ExportSettings& other);

    static std::string_view customSortKey(std::string_view name) {
        constexpr std::string_view prefix = "custom.";
        return name.starts_with(prefix) ? name.substr(prefix.size()) : std::string_view{};
    }

    // Only a text template with {raw} and a field list with raw need the original line of every entry.
    bool usesRawText() const {
        if (format.value_or(ExportFormat::PLAINTEXT) == ExportFormat::PLAINTEXT) return textFormatString && textFormatString->contains("{raw}");
        return std::ranges::contains(fieldsToExport, decltype(ExportFieldMapping::field)(LogEntryField::RAW), &ExportFieldMapping::field);
    }
};

// --- JSON Conversion for ExportSettings ---
void to_json(nlohmann::json& j, const ExportSettings& es);
void from_json(const nlohmann::json& j, ExportSettings& es);
std::string dumpLogJson(const nlohmann::json& value, int indent = -1, LogControls logControls = LogControls::Keep);

class Exporter {
public:
    static constexpr std::string_view PLACEHOLDER_RAW = "{raw}";

    // Unified export method that takes ExportSettings
    void exportLogEntries(
        std::ostream& os,
        const std::vector<LogEntry>& entries,
        const ExportSettings& settings);

    // Write a single entry in PLAINTEXT, CSV, or NDJSON format.
    void exportLogEntry(
        std::ostream& os,
        const LogEntry& entry,
        const ExportSettings& settings);

    // Writes entries one by one as the JSON document that exportLogEntries writes for all of them.
    // Without end(), the document stays incomplete.
    class JsonDocument {
    public:
        JsonDocument(std::ostream& os, const ExportSettings& settings);
        JsonDocument(const JsonDocument&) = delete; // A copy would count its own entries.
        void write(const LogEntry& entry);
        void end();

    private:
        std::ostream& os_;
        int indent_; // Negative for one line
        std::string fieldIndent_;
        std::string entryIndent_;
        bool includeSummary_;
        LogControls logControls_;
        std::vector<ExportFieldMapping> fields_;
        size_t count_ = 0;
    };

    // A stream keeps the columns and control handling chosen at construction.
    class NdjsonWriter {
    public:
        NdjsonWriter(std::ostream& os, const ExportSettings& settings);
        void write(const LogEntry& entry) const;

    private:
        std::ostream& os_;
        LogControls logControls_;
        std::vector<ExportFieldMapping> fields_;
    };

    // Write the CSV header row for a field list.
    void exportCsvHeader(
        std::ostream& os,
        const std::vector<ExportFieldMapping>& fields,
        char separator = ',',
        LogControls logControls = LogControls::Keep);

    // Format a single CSV field with RFC 4180 quoting/escaping. Public and static
    // so both the batch CSV exporter and the streaming CSV path share one escaper.
    static std::string formatCsvField(const std::string& value, char separator);

    // A terminal acts on control characters. Writes them in a visible form, such as ^[ for ESC and <U+009B> for a C1 control.
    static std::string visibleControls(std::string text, LogControls logControls);

private:
    // Exports filtered log entries as JSON
    void exportAsJson(
        std::ostream& os, 
        const std::vector<LogEntry>& entries, 
        const ExportSettings& settings);

    // Exports filtered log entries as CSV
    void exportAsCsv(
        std::ostream& os, 
        const std::vector<LogEntry>& entries, 
        const ExportSettings& settings);

    void exportAsText(
        std::ostream& os, 
        const std::vector<LogEntry>& entries, 
        const ExportSettings& settings);

    // XML export
    void exportAsXml(
        std::ostream& os,
        const std::vector<LogEntry>& entries,
        const ExportSettings& settings);

    // NDJSON export
    void exportAsNdjson(
        std::ostream& os,
        const std::vector<LogEntry>& entries,
        const ExportSettings& settings);

    void exportCsvRow(
        std::ostream& os,
        const LogEntry& entry,
        const std::vector<ExportFieldMapping>& fields,
        char separator,
        LogControls logControls);

    static nlohmann::json buildEntryJson(
        const LogEntry& entry,
        const std::vector<ExportFieldMapping>& resolvedFields);

    static nlohmann::json buildDefaultEntryJson(
        const LogEntry& entry,
        bool includeExtendedFields);

    static std::string formatEntryForText(
        const LogEntry& entry,
        const std::string& formatString,
        bool useColors,
        LogControls logControls);

        static std::vector<ExportFieldMapping> defaultExportFieldMappings();
        static std::vector<ExportFieldMapping> entryExportFieldMappings(const LogEntry& entry);
        static std::vector<ExportFieldMapping> resolveExportFieldMappings(
            const std::vector<ExportFieldMapping>& fields);
        static bool isDefaultStandardFieldName(std::string_view key, bool includeExtendedFields) noexcept;
        static std::string disambiguateCustomKey(
            const std::map<std::string, std::string>& customFields,
            std::string_view key);

        static std::string outputName(const ExportFieldMapping& mapping);
        static std::string fieldValue(const LogEntry& entry, const ExportFieldMapping& mapping);
        static std::string standardFieldValue(
            const LogEntry& entry,
            LogEntryField field,
            const std::optional<std::string>& datetimeFormat);
    
        // Static constexpr string_views for text format placeholders
        static constexpr std::string_view PLACEHOLDER_LEVEL = "{level}";
        static constexpr std::string_view PLACEHOLDER_ID = "{id}";
        static constexpr std::string_view PLACEHOLDER_TIMESTAMP = "{timestamp}";
        static constexpr std::string_view PLACEHOLDER_TIMESTAMP_PREFIX = "{timestamp:";
        static constexpr std::string_view PLACEHOLDER_MESSAGE = "{message}";
        static constexpr std::string_view PLACEHOLDER_SOURCE_FILE = "{sourceFile}";
        static constexpr std::string_view PLACEHOLDER_LINE_NUMBER = "{lineNumber}";
        static constexpr std::string_view PLACEHOLDER_THREAD_ID = "{threadId}";
        static constexpr std::string_view PLACEHOLDER_MODULE = "{module}";
        static constexpr std::string_view PLACEHOLDER_HOST = "{host}";
        static constexpr std::string_view PLACEHOLDER_CUSTOM_FIELDS = "{customFields}";
        static constexpr std::string_view PLACEHOLDER_CUSTOM_PREFIX = "{custom.";
    };
