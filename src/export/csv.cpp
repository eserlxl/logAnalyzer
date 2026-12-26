// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "export/core.h"
#include "utils/string.h"
#include <vector>
#include <string>

void Exporter::exportCsvHeader(
    std::ostream& os,
    const std::vector<ExportFieldMapping>& fields,
    char separator) {
    if (fields.empty()) {
        return;
    }
    const auto resolvedFields = resolveExportFieldMappings(fields);
    for (size_t i = 0; i < resolvedFields.size(); ++i) {
        const auto& fieldMapping = resolvedFields[i];
        std::string headerName;
        std::visit([&](auto&& arg) {
            using T = std::decay_t<decltype(arg)>;
            if constexpr (std::is_same_v<T, std::string>) {
                headerName = fieldMapping.customHeader.empty() ? arg : fieldMapping.customHeader;
            } else if constexpr (std::is_same_v<T, LogEntryField>) {
                headerName = fieldMapping.customHeader.empty() ? Utils::logEntryFieldToString(arg) : fieldMapping.customHeader;
            }
        }, fieldMapping.field);

        os << formatCsvField(headerName, separator);
        if (i < resolvedFields.size() - 1) os << separator;
    }
    os << '\n';
}

void Exporter::exportCsvRow(
    std::ostream& os,
    const LogEntry& entry,
    const std::vector<ExportFieldMapping>& fields,
    char separator) {
    for (size_t i = 0; i < fields.size(); ++i) {
        const auto& fieldMapping = fields[i];
        std::string value_str;
        std::visit([&](auto&& arg) {
            using T = std::decay_t<decltype(arg)>;
            if constexpr (std::is_same_v<T, std::string>) {
                if (auto it = entry.customFields.find(arg); it != entry.customFields.end()) {
                    value_str = it->second;
                }
            } else if constexpr (std::is_same_v<T, LogEntryField>) {
                value_str = standardFieldValue(entry, arg, fieldMapping.datetimeFormat);
            }
        }, fieldMapping.field);

        os << formatCsvField(value_str, separator);
        if (i < fields.size() - 1) os << separator;
    }
    os << '\n';
}

// Exports filtered log entries as CSV
void Exporter::exportAsCsv(
    std::ostream& os,
    const std::vector<LogEntry>& entries,
    const ExportSettings& settings) {

    std::vector<ExportFieldMapping> fieldsToConsider = getEffectiveExportFieldMappings(entries, settings);
    const char separator = settings.separator.value_or(',');

    if (settings.includeHeader.value_or(true) && !fieldsToConsider.empty()) {
        exportCsvHeader(os, fieldsToConsider, separator);
    }

    ExportSettings rowSettings = settings;
    rowSettings.format = ExportFormat::CSV;
    rowSettings.fieldsToExport = std::move(fieldsToConsider);
    for (const auto& entry : entries) {
        exportLogEntry(os, entry, rowSettings);
    }
}
