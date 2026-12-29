// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "config/core.h"
#include "config/utils.h"
#include <algorithm>

void ConfigUtils::mergeFieldMappings(std::vector<FieldMapping>& base, const std::vector<FieldMapping>& mappings) {
    // The new list replaces a field as a whole: it may name one field several times.
    // The field keeps its place, because the parser lets a later mapping overwrite an earlier one.
    std::vector<FieldMapping> merged;
    std::vector<bool> placed(mappings.size());
    const auto place = [&](const auto& belongsHere) {
        for (size_t i = 0; i < mappings.size(); ++i) {
            if (placed[i] || !belongsHere(mappings[i])) continue;
            merged.push_back(mappings[i]);
            placed[i] = true;
        }
    };
    for (const auto& old : base) {
        // Text input reads a group and JSON input a key, so a mapping with only one of them leaves the other kind alone.
        const bool replaced = std::ranges::any_of(mappings, [&](const FieldMapping& mapping) {
            return mapping.field == old.field && (mapping.key.has_value() == old.key.has_value() ||
                                                  mapping.groupIndex.has_value() == old.groupIndex.has_value());
        });
        if (replaced) place([&](const FieldMapping& mapping) { return mapping.field == old.field; });
        else merged.push_back(old);
    }
    place([](const FieldMapping&) { return true; });
    base = std::move(merged);
}

LogAnalyzerSettings& LogAnalyzerSettings::replaceFieldMapping(std::variant<LogEntryField, std::string> field, int groupIndex, const std::string& format) {
    if (groupIndex <= 0) return *this; // Validation: groupIndex must be positive
    FieldMapping mapping;
    mapping.field = std::move(field);
    mapping.groupIndex = static_cast<size_t>(groupIndex);
    if (!format.empty()) mapping.formats.push_back(format);
    ConfigUtils::mergeFieldMappings(fieldMappings, {mapping});
    return *this;
}

void LogAnalyzerSettings::merge(const LogAnalyzerSettings& other) {
    // Overwrite simple scalar values if the source has them set to a non-default.
    if (!other.lineParsePattern.empty() && other.lineParsePattern != DEFAULT_LOG_REGEX_PATTERN_INTERNAL) {
        lineParsePattern = other.lineParsePattern;
    }
    if (other.recognizeFormats) recognizeFormats = true;
    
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
            return a.field == b.field && a.groupIndex == b.groupIndex && a.key == b.key && a.formats == b.formats &&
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
