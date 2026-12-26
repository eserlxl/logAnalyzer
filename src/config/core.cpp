// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "config/core.h"
#include "config/utils.h"
#include <algorithm>

void ConfigUtils::mergeFieldMappings(std::vector<FieldMapping>& base, const std::vector<FieldMapping>& mappings) {
    // The new list replaces a field as a whole: it may name one field several times.
    std::erase_if(base, [&](const FieldMapping& old) {
        return std::ranges::contains(mappings, old.field, &FieldMapping::field);
    });
    base.insert(base.end(), mappings.begin(), mappings.end());
}

void LogAnalyzerSettings::merge(const LogAnalyzerSettings& other) {
    // Overwrite simple scalar values if the source has them set to a non-default.
    if (!other.lineParsePattern.empty() && other.lineParsePattern != DEFAULT_LOG_REGEX_PATTERN_INTERNAL) {
        lineParsePattern = other.lineParsePattern;
    }
    
    // For optionals, overwrite if 'other' has a value.
    if (other.logEntryStartPattern) {
        logEntryStartPattern = other.logEntryStartPattern;
    }
    
    if (other.caseSensitiveParsing) {
        caseSensitiveParsing = other.caseSensitiveParsing;
    }

    if (other.maxMultilineBufferSize) {
        maxMultilineBufferSize = other.maxMultilineBufferSize;
    }

    if (other.parserErrorAction) {
        parserErrorAction = other.parserErrorAction;
    }

    // A default-constructed overlay carries mappings even when only a scalar was set.
    static const auto defaults = LogAnalyzerSettings{}.fieldMappings;
    const bool defaultMappings = std::ranges::equal(other.fieldMappings, defaults,
        [](const FieldMapping& a, const FieldMapping& b) {
            return a.field == b.field && a.groupIndex == b.groupIndex && a.formats == b.formats &&
                   a.customFieldType == b.customFieldType && a.compiledKvPattern == b.compiledKvPattern;
        });
    if (!defaultMappings) {
        ConfigUtils::mergeFieldMappings(fieldMappings, other.fieldMappings);
    }

    if (!other.customLogLevelMappings.empty()) {
        for (const auto& [key, value] : other.customLogLevelMappings) {
            customLogLevelMappings[key] = value;
        }
    }
    
    if (!other.filterRules.empty()) {
        filterRules.insert(filterRules.end(), other.filterRules.begin(), other.filterRules.end());
    }
    
    if (!other.statisticConfigs.empty()) {
        statisticConfigs.insert(statisticConfigs.end(), other.statisticConfigs.begin(), other.statisticConfigs.end());
    }
    
    // Use ExportSettings::merge
    exportSettings.merge(other.exportSettings);

    if (other.rootFilterExpression) {
        rootFilterExpression = other.rootFilterExpression;
    }
}


LogAnalyzerSettings LogAnalyzerSettings::createDefault() {
    // The constructor already initializes with default values.
    // Return a default-constructed object.
    return {};
}
