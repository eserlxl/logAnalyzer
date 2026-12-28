// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/log/writer.h"
#include "analyzer/core.h"
#include "export/core.h"

LogWriter::LogWriter(const LogAnalyzer& analyzer) : analyzer_(analyzer) {}

std::string LogWriter::formatEntry(const LogEntry& entry, const FormattingOptions& options) const {
    return Exporter::formatEntryForText(entry, options.overallFormat, options.useColor, &options);
}

std::string LogWriter::formatEntry(const LogEntry& entry, std::string_view dateTimeFormat, bool useColor) const {
    FormattingOptions options;
    options.dateTimeFormat = dateTimeFormat;
    options.useColor = useColor;
    return formatEntry(entry, options);
}

void LogWriter::printFilteredEntriesInternal(std::ostream& out, const filter::FilterCriteria& criteria, const FormattingOptions& options) const {
    auto exprResult = analyzer_.createFilterExpressionFromCriteria(criteria);
    if (!exprResult) {
        out << "Error: Invalid filter criteria: " << exprResult.error().message << '\n';
        return;
    }
    auto filteredEntriesExpected = analyzer_.getFilteredEntries(*exprResult);

    if (filteredEntriesExpected) {
        const auto& filteredEntries = *filteredEntriesExpected;
        for (const auto& entry : filteredEntries) {
            out << formatEntry(entry, options) << '\n';
        }
    } else {
        // More informative error message
        out << "Error: Failed to retrieve filtered log entries or no entries matched the criteria." << '\n';
    }
}

void LogWriter::printFilteredEntries(std::ostream& out, const filter::FilterCriteria& criteria, const FormattingOptions& options) const {
    printFilteredEntriesInternal(out, criteria, options);
}

void LogWriter::printFilteredEntries(std::ostream& out, const filter::FilterCriteria& criteria, std::string_view overallFormatString) const {
    FormattingOptions options;
    // Set the overall format string from the parameter. Other options use their default values.
    options.overallFormat = overallFormatString;
    printFilteredEntriesInternal(out, criteria, options);
}
