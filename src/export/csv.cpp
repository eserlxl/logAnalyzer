// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "export/core.h"
#include <iostream>
#include <set>
#include <string_view>
#include <vector>
#include <string>

void Exporter::exportCsvHeader(
    std::ostream& os,
    const std::vector<ExportFieldMapping>& fields,
    char separator,
    LogControls logControls) {
    if (fields.empty()) {
        return;
    }
    const auto resolvedFields = resolveExportFieldMappings(fields);
    for (size_t i = 0; i < resolvedFields.size(); ++i) {
        os << formatCsvField(visibleControls(outputName(resolvedFields[i]), logControls), separator);
        if (i < resolvedFields.size() - 1) os << separator;
    }
    os << '\n';
}

void Exporter::exportCsvRow(
    std::ostream& os,
    const LogEntry& entry,
    const std::vector<ExportFieldMapping>& fields,
    char separator,
    LogControls logControls) {
    for (size_t i = 0; i < fields.size(); ++i) {
        auto value = fieldValue(entry, fields[i]);
        if (logControls != LogControls::Keep) value = visibleControls(std::move(value), logControls);
        os << formatCsvField(value, separator);
        if (i < fields.size() - 1) os << separator;
    }
    os << '\n';
}

// Exports filtered log entries as CSV
void Exporter::exportAsCsv(
    std::ostream& os,
    const std::vector<LogEntry>& entries,
    const ExportSettings& settings) {

    const bool includeHeader = settings.includeHeader.value_or(true);
    if (entries.empty() && !includeHeader) return;

    std::vector<ExportFieldMapping> defaults;
    if (settings.fieldsToExport.empty()) {
        defaults = defaultExportFieldMappings();
        std::set<std::string_view> keys;
        for (const auto& entry : entries) {
            for (const auto& [key, value] : entry.customFields) {
                keys.insert(key);
            }
        }
        if (keys.size() > 1000) {
            std::cerr << "Warning: Each of the " << keys.size() << " key names becomes a CSV column, and every row fills all of them. "
                         "Choose the columns with --csv-fields to keep the output small.\n";
        }
        for (const auto key : keys) {
            defaults.emplace_back(std::string(key));
        }
    }

    const auto& fields = settings.fieldsToExport.empty() ? defaults : settings.fieldsToExport;
    const char separator = settings.separator.value_or(',');
    if (includeHeader) {
        exportCsvHeader(os, fields, separator, settings.logControls);
    }
    for (const auto& entry : entries) {
        exportCsvRow(os, entry, fields, separator, settings.logControls);
    }
}
