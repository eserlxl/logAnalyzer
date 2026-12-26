// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "export/core.h"
#include "utils/string.h"
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <set>

using json = nlohmann::json;

ErrorCode::Result<ExportFieldMapping> ExportFieldMapping::fromName(
    const std::string& name, const std::string& header) {
    constexpr std::string_view customPrefix = "custom.";
    if (name.empty() || name == customPrefix) {
        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Field name cannot be empty."));
    }
    if (name.starts_with(customPrefix)) {
        return ExportFieldMapping(name.substr(customPrefix.size()), header.empty() ? name : header);
    }
    const auto field = Utils::stringToLogEntryField(name);
    if (field != LogEntryField::UNKNOWN) {
        return ExportFieldMapping(field, header);
    }
    return ExportFieldMapping(name, header);
}

std::string dumpLogJson(const json& value, int indent) {
    return value.dump(indent, ' ', false, json::error_handler_t::replace);
}

// Merge implementation for ExportSettings
void ExportSettings::merge(const ExportSettings& other) {
    if (other.outputPath) outputPath = other.outputPath;
    if (other.format) format = other.format;
    if (!other.fieldsToExport.empty()) fieldsToExport = other.fieldsToExport; // Replace for now, or append? Usually fields list is a complete set.
    if (other.includeHeader) includeHeader = other.includeHeader;
    if (other.jsonIndent) jsonIndent = other.jsonIndent;
    if (other.separator) separator = other.separator;
    if (other.textFormatString) textFormatString = other.textFormatString;
    if (other.useAnsiColors) useAnsiColors = other.useAnsiColors;
    if (other.sortBy) sortBy = other.sortBy;
    if (other.sortOrder) sortOrder = other.sortOrder;
    if (other.outputNoColor) outputNoColor = other.outputNoColor;
    if (other.textOutputFormat) textOutputFormat = other.textOutputFormat;
    if (other.includeSummary) includeSummary = other.includeSummary;
    if (other.prettyPrint) prettyPrint = other.prettyPrint;
    if (other.csvSeparator) csvSeparator = other.csvSeparator;
    
    if (!other.csvFields.empty()) csvFields = other.csvFields;
    if (!other.jsonFields.empty()) jsonFields = other.jsonFields;
    
    if (other.topMessagesCount) topMessagesCount = other.topMessagesCount;
    if (other.streamMode) streamMode = other.streamMode;
    if (other.tailMode) tailMode = other.tailMode;
    if (other.tailInterval) tailInterval = other.tailInterval;
}

void Exporter::exportLogEntries(
    std::ostream& os,
    const std::vector<LogEntry>& entries,
    const ExportSettings& settings) {

    // Default to PLAINTEXT if not set
    ExportFormat effectiveFormat = settings.format.value_or(ExportFormat::PLAINTEXT);

    switch (effectiveFormat) {
        case ExportFormat::JSON:
            exportAsJson(os, entries, settings);
            break;
        case ExportFormat::CSV:
            exportAsCsv(os, entries, settings);
            break;
        case ExportFormat::PLAINTEXT:
            exportAsText(os, entries, settings);
            break;
        case ExportFormat::NDJSON:
            exportAsNdjson(os, entries, settings);
            break;
        case ExportFormat::XML:
            exportAsXml(os, entries, settings);
            break;
        case ExportFormat::UNKNOWN:
        default:
            throw ExportException("Unknown or unsupported export format specified.");
    }
}

void Exporter::exportLogEntry(
    std::ostream& os,
    const LogEntry& entry,
    const ExportSettings& settings) {

    const ExportFormat effectiveFormat = settings.format.value_or(ExportFormat::PLAINTEXT);
    switch (effectiveFormat) {
        case ExportFormat::PLAINTEXT:
            os << formatEntryForText(
                entry,
                settings.textFormatString.value_or("{timestamp} [{level}] {message}"),
                settings.useAnsiColors.value_or(false)) << '\n';
            break;
        case ExportFormat::CSV: {
            const char separator = settings.separator.value_or(',');
            if (!settings.fieldsToExport.empty()) {
                exportCsvRow(os, entry, settings.fieldsToExport, separator);
            } else {
                exportCsvRow(os, entry, entryExportFieldMappings(entry), separator);
            }
            break;
        }
        case ExportFormat::NDJSON:
            exportNdjsonEntry(os, entry, settings);
            break;
        case ExportFormat::JSON:
        case ExportFormat::XML:
        case ExportFormat::UNKNOWN:
        default:
            throw ExportException("Single-entry export only supports PLAINTEXT, CSV, or NDJSON format.");
    }
}

std::vector<ExportFieldMapping> Exporter::defaultExportFieldMappings() {
    return {{LogEntryField::ID, "ID"}, {LogEntryField::TIMESTAMP, "TIMESTAMP"},
            {LogEntryField::LEVEL, "LEVEL"}, {LogEntryField::MESSAGE, "MESSAGE"}};
}

std::vector<ExportFieldMapping> Exporter::entryExportFieldMappings(const LogEntry& entry) {
    auto fields = defaultExportFieldMappings();
    for (const auto& [key, value] : entry.customFields) {
        fields.emplace_back(key);
    }
    return fields;
}

bool Exporter::isDefaultStandardFieldName(std::string_view key, bool includeExtendedFields) noexcept {
    if (key == "ID" || key == "TIMESTAMP" || key == "LEVEL" || key == "MESSAGE") {
        return true;
    }
    if (!includeExtendedFields) {
        return false;
    }
    return key == "SOURCE_FILE" || key == "LINE_NUMBER" || key == "THREAD_ID" ||
           key == "MODULE" || key == "HOST";
}

std::string Exporter::disambiguateCustomKey(
    const std::map<std::string, std::string>& customFields,
    std::string_view key) {
    std::string name(key);
    do {
        name.insert(0, "custom.");
    } while (customFields.contains(name));
    return name;
}

std::vector<ExportFieldMapping> Exporter::resolveExportFieldMappings(
    const std::vector<ExportFieldMapping>& fields) {
    auto resolved = fields;

    const auto outputName = [](const ExportFieldMapping& fm) -> std::string {
        if (!fm.customHeader.empty()) {
            return fm.customHeader;
        }
        return std::visit([](const auto& arg) -> std::string {
            using T = std::decay_t<decltype(arg)>;
            if constexpr (std::is_same_v<T, LogEntryField>) {
                return Utils::logEntryFieldToString(arg);
            } else {
                return arg;
            }
        }, fm.field);
    };

    std::set<std::string> standardNames;
    for (const auto& fm : resolved) {
        if (std::holds_alternative<LogEntryField>(fm.field)) {
            const auto field = std::get<LogEntryField>(fm.field);
            if (field != LogEntryField::UNKNOWN && field != LogEntryField::CUSTOM) {
                standardNames.insert(outputName(fm));
            }
        }
    }

    // Reserve non-colliding names first so disambiguated custom fields never overwrite them.
    std::set<std::string> occupied = standardNames;
    for (const auto& fm : resolved) {
        if (std::holds_alternative<std::string>(fm.field)) {
            const std::string name = outputName(fm);
            if (!standardNames.contains(name)) {
                occupied.insert(name);
            }
        }
    }

    for (auto& fm : resolved) {
        if (std::holds_alternative<std::string>(fm.field)) {
            std::string name = outputName(fm);
            if (standardNames.contains(name)) {
                do {
                    name.insert(0, "custom.");
                } while (occupied.contains(name));
                fm.customHeader = name;
                occupied.insert(name);
            }
        }
    }

    return resolved;
}

std::vector<ExportFieldMapping> Exporter::getEffectiveExportFieldMappings(
    const std::vector<LogEntry>& entries,
    const ExportSettings& settings) {

    if (!settings.fieldsToExport.empty()) {
        return resolveExportFieldMappings(settings.fieldsToExport);
    }

    auto effectiveFields = defaultExportFieldMappings();
    std::set<std::string> uniqueCustomFieldNames;
    for (const auto& entry : entries) {
        for (const auto& [key, val] : entry.customFields) {
            uniqueCustomFieldNames.insert(key);
        }
    }
    for (const auto& fieldName : uniqueCustomFieldNames) {
        effectiveFields.emplace_back(fieldName, fieldName);
    }
    return resolveExportFieldMappings(effectiveFields);
}

std::string Exporter::formatCsvField(const std::string& value, char separator) {
    bool needsQuotes = value.empty() || value.find(separator) != std::string::npos || value.find('"') != std::string::npos || value.find('\n') != std::string::npos || value.find('\r') != std::string::npos;
    if (!needsQuotes) {
        return value;
    }
    std::string escaped = "\"";
    for (char c : value) {
        if (c == '"') escaped += "\"\"";
        else escaped += c;
    }
    escaped += "\"";
    return escaped;
}

std::string Exporter::standardFieldValue(
    const LogEntry& entry,
    LogEntryField field,
    const std::optional<std::string>& datetimeFormat) {
    switch (field) {
        case LogEntryField::ID:
            return entry.id ? std::to_string(*entry.id) : "";
        case LogEntryField::TIMESTAMP:
            if (entry.timestamp) {
                return datetimeFormat ?
                    Utils::formatTimestamp(*entry.timestamp, *datetimeFormat) :
                    Utils::formatTimestamp(*entry.timestamp);
            }
            return "";
        case LogEntryField::LEVEL: return Utils::logLevelToString(entry.level);
        case LogEntryField::MESSAGE: return entry.message;
        case LogEntryField::SOURCE_FILE: return entry.sourceFile;
        case LogEntryField::LINE_NUMBER:
            return entry.sourceLineNumber ? std::to_string(*entry.sourceLineNumber) : "";
        case LogEntryField::THREAD_ID: return entry.threadId.value_or("");
        case LogEntryField::MODULE: return entry.module.value_or("");
        case LogEntryField::HOST: return entry.host.value_or("");
        case LogEntryField::STRUCTURED_FIELD: return entry.structuredData.value_or("");
        default: return "";
    }
}
