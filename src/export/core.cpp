// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "export/core.h"
#include "utils/dedup.h"
#include "utils/string.h"
#include <chrono>
#include <format>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <set>

ErrorCode::Result<ExportFieldMapping> ExportFieldMapping::fromName(
    const std::string& name, const std::string& header) {
    constexpr std::string_view customPrefix = "custom.";
    if (name.empty() || name == customPrefix) {
        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Field name cannot be empty."));
    }
    if (name.starts_with(customPrefix)) {
        ExportFieldMapping mapping(name.substr(customPrefix.size()), header.empty() ? name : header);
        mapping.prefixedName = name;
        return mapping;
    }
    const auto field = Utils::caseInsensitiveEquals(name, "raw") ? LogEntryField::RAW : Utils::stringToLogEntryField(name);
    if (field != LogEntryField::UNKNOWN) {
        return ExportFieldMapping(field, header);
    }
    return ExportFieldMapping(name, header);
}

const std::string& ExportFieldMapping::matchingPrefixedName() const {
    static const std::string empty;
    const auto* key = std::get_if<std::string>(&field);
    return key && !key->empty() && ExportSettings::customSortKey(prefixedName) == *key ? prefixedName : empty;
}

// Merge implementation for ExportSettings
void ExportSettings::merge(const ExportSettings& other) {
    if (other.outputPath) outputPath = other.outputPath;
    if (other.format) format = other.format;
    if (!other.fieldsToExport.empty()) fieldsToExport = other.fieldsToExport;
    if (other.includeHeader) includeHeader = other.includeHeader;
    if (other.jsonIndent) jsonIndent = other.jsonIndent;
    if (other.separator) separator = other.separator;
    if (other.textFormatString) textFormatString = other.textFormatString;
    if (other.useAnsiColors) useAnsiColors = other.useAnsiColors;
    if (other.sortBy || !other.customSortField.empty()) {
        sortBy = other.sortBy;
        customSortField = other.customSortField;
    }
    if (other.sortOrder) sortOrder = other.sortOrder;
    if (other.includeSummary) includeSummary = other.includeSummary;
    if (other.keepRecognizedText) keepRecognizedText = true;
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
                settings.keepRecognizedText && entry.raw ? std::string(PLACEHOLDER_RAW)
                                                         : settings.textFormatString.value_or("{timestamp} [{level}] {message}"),
                settings.useAnsiColors.value_or(false), settings.logControls) << '\n';
            break;
        case ExportFormat::CSV: {
            const char separator = settings.separator.value_or(',');
            if (!settings.fieldsToExport.empty()) {
                exportCsvRow(os, entry, settings.fieldsToExport, separator, settings.logControls);
            } else {
                exportCsvRow(os, entry, entryExportFieldMappings(entry), separator, settings.logControls);
            }
            break;
        }
        case ExportFormat::NDJSON:
            NdjsonWriter(os, settings).write(entry);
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

std::string Exporter::outputName(const ExportFieldMapping& mapping) {
    if (!mapping.customHeader.empty()) return mapping.customHeader;
    if (const auto* key = std::get_if<std::string>(&mapping.field)) return *key;
    return Utils::logEntryFieldToString(std::get<LogEntryField>(mapping.field));
}

std::string Exporter::fieldValue(const LogEntry& entry, const ExportFieldMapping& mapping) {
    if (const auto* key = std::get_if<std::string>(&mapping.field)) {
        const auto it = Utils::findCustomField(entry, mapping.matchingPrefixedName(), *key);
        return it == entry.customFields.end() ? "" : it->second;
    }
    return standardFieldValue(entry, std::get<LogEntryField>(mapping.field), mapping.datetimeFormat);
}

std::vector<ExportFieldMapping> Exporter::resolveExportFieldMappings(
    const std::vector<ExportFieldMapping>& fields) {
    auto resolved = fields;

    std::set<std::string> standardNames;
    for (auto& fm : resolved) {
        if (fm.customHeader.empty()) fm.customHeader = outputName(fm);
        if (std::holds_alternative<LogEntryField>(fm.field)) {
            const auto field = std::get<LogEntryField>(fm.field);
            if (field != LogEntryField::UNKNOWN && field != LogEntryField::CUSTOM) {
                standardNames.insert(fm.customHeader);
            }
        }
    }

    // Reserve non-colliding names first so disambiguated custom fields never overwrite them.
    std::set<std::string> occupied = standardNames;
    for (const auto& fm : resolved) {
        if (std::holds_alternative<std::string>(fm.field) && !standardNames.contains(fm.customHeader)) {
            occupied.insert(fm.customHeader);
        }
    }

    for (auto& fm : resolved) {
        auto& name = fm.customHeader;
        if (std::holds_alternative<std::string>(fm.field) && standardNames.contains(name)) {
            do {
                name.insert(0, "custom.");
            } while (occupied.contains(name));
            occupied.insert(name);
        }
    }

    return resolved;
}

std::string Exporter::visibleControls(std::string text, LogControls logControls) {
    if (logControls == LogControls::Keep) return text;

    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = text[i];
        const unsigned char next = i + 1 < text.size() ? text[i + 1] : 0;
        if (logControls == LogControls::ShowExceptColors && c == '\033' && next == '[') {
            const auto end = text.find_first_not_of("0123456789;:", i + 2);
            if (end != std::string::npos && text[end] == 'm') {
                result.append(text, i, end - i + 1);
                i = end;
                continue;
            }
        }
        if (c < 0x20 && c != '\t' && c != '\n') {
            result += '^';
            result += static_cast<char>(c ^ 0x40);
        } else if (c == 0x7f) {
            result += "^?";
        } else if (c == 0xc2 && next >= 0x80 && next <= 0x9f) {
            result += std::format("<U+{:04X}>", next);
            ++i;
        } else if (c == 0xc2 && i + 1 == text.size()) {
            result += "\xef\xbf\xbd"; // The text that follows could make a C1 control of it.
        } else {
            result += text[i];
        }
    }
    return result;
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
        case LogEntryField::RAW: return entry.raw.value_or("");
        default: return "";
    }
}
