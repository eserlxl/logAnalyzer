// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "config/settings.h"
#include "config/utils.h"
#include "core/log/parser_utils.h"
#include "stats/helpers.h"
#include <map>
#include <regex>
#include <set>
#include <string_view>
#include <optional>

using stats::detail::normalizeTargetFieldName;

namespace LogAnalyzerInternal {
std::vector<std::string> validateExportSettings(const ExportSettings& settings);
}

namespace {

template <typename T>
void validateOptionalPositiveIntParam(const StatisticConfig& sc,
                                      const std::string& typeStr,
                                      const std::string& paramName,
                                      std::vector<std::string>& errors) {
    auto it = sc.params.find(paramName);
    if (it == sc.params.end()) {
        return;
    }
    if (T parsed; !stats::detail::tryParseStrictPositiveInt(it->second, parsed)) {
        errors.push_back("Parameter '" + paramName + "' for statistic '" + typeStr +
                         "' has invalid value '" + it->second + "': must be a positive integer.");
    }
}

} // namespace

std::vector<std::string> LogAnalyzerSettings::validate() const {
    return validateValues(true, {});
}

std::vector<std::string> LogAnalyzerSettings::validateValues(bool checkGroupCount, const std::vector<size_t>& ruleIndices) const {
    auto errors = LogAnalyzerInternal::validateExportSettings(exportSettings);
    for (const auto& mapping : exportSettings.fieldsToExport) {
        if (const auto* name = std::get_if<std::string>(&mapping.field); name && Utils::isBlank(*name)) {
            errors.push_back("ExportFieldMapping 'field': Field name cannot be empty.");
        }
    }
    if (Utils::trim(version).empty()) {
        errors.push_back("Invalid value for 'version'. Expected non-empty string.");
    }
    for (const auto& [key, level] : customLogLevelMappings) {
        if (!key.empty() && Utils::trim(key).empty()) {
            errors.push_back("Invalid customLogLevelMappings key: key cannot be blank.");
        }
    }

    // Validate regex patterns
    std::optional<size_t> groupCount;
    try {
        const auto pattern = Utils::compileRegex(lineParsePattern);
        if (checkGroupCount) groupCount = pattern.mark_count();
    } catch (const std::regex_error& e) {
        errors.push_back("Invalid regex pattern for 'lineParsePattern' (--pattern): '" + lineParsePattern + "': " + e.what());
    }

    if (logEntryStartPattern) {
        try {
            Utils::compileRegex(*logEntryStartPattern);
        } catch (const std::regex_error& e) {
            errors.push_back("Invalid regex pattern for 'logEntryStartPattern' (--multiline-start-pattern): '" + *logEntryStartPattern + "': " + e.what());
        }
    }

    // Validate field mappings
    if (fieldMappings.empty()) {
        errors.push_back("'fieldMappings' cannot be empty for parsing to work.");
    }
    for (const auto& fm : fieldMappings) {
        if (fm.key && fm.key->empty()) errors.push_back("FieldMapping 'key' must not be empty.");
        if (fm.customFieldType && Utils::isBlank(*fm.customFieldType)) {
            errors.push_back("FieldMapping 'customFieldType' cannot be empty.");
        }
        if (!fm.groupIndex) {
            if (!fm.key) errors.push_back("FieldMapping is missing required 'groupIndex'.");
        } else if (*fm.groupIndex == 0 || (groupCount && *fm.groupIndex > *groupCount)) {
            const auto* field = std::get_if<LogEntryField>(&fm.field);
            const auto name = field ? Utils::logEntryFieldToString(*field) : std::get<std::string>(fm.field);
            auto message = "FieldMapping for '" + name + "' uses invalid group " + std::to_string(*fm.groupIndex) + ".";
            if (groupCount) {
                message += " 'lineParsePattern' (--pattern) has " + std::to_string(*groupCount) +
                           (*groupCount == 1 ? " capture group." : " capture groups.");
            }
            if (*fm.groupIndex == 0) {
                message += " Capture groups start at 1.";
            }
            errors.push_back(std::move(message));
        }
        if (auto pattern = fm.compileKvPattern(); !pattern) {
            errors.push_back(pattern.error().message);
        }
    }

    for (size_t i = 0; i < filterRules.size(); ++i) {
        if (auto condition = filter::createFilterRuleCondition(filterRules[i]); !condition) {
            const auto index = ruleIndices.empty() ? i : ruleIndices[i];
            errors.push_back("filterRules[" + std::to_string(index) + "]: " + condition.error().message);
        }
    }

    // Unlisted statistics accept no parameters.
    static const std::map<StatisticType, std::set<std::string_view>> statisticParameters{
        {StatisticType::TOP_MESSAGES, {config_keys::TOP_N}},
        {StatisticType::FIELD_VALUE_COUNT, {config_keys::TARGET_FIELD, config_keys::CUSTOM_FIELD_KEY}},
        {StatisticType::TOP_N_FIELD_VALUES, {config_keys::TOP_N, config_keys::TARGET_FIELD, config_keys::CUSTOM_FIELD_KEY}},
        {StatisticType::TIME_BUCKET_HISTOGRAM, {"bucket"}},
        {StatisticType::MOVING_AVERAGE_RATE, {"bucket"}},
        {StatisticType::PERCENTILE_STATS, {"field", "percentiles"}},
        {StatisticType::FIND_GAPS, {"threshold_ms"}},
    };
    for (const auto& sc : statisticConfigs) {
        if (sc.type == StatisticType::UNKNOWN) {
            errors.push_back("StatisticConfig has an unrecognized type.");
            continue;
        }

        std::string typeStr = Utils::statisticTypeToString(sc.type);
        const auto known = statisticParameters.find(sc.type);
        for (const auto& [key, value] : sc.params) {
            if (known == statisticParameters.end() || !known->second.contains(key)) {
                errors.push_back("Unknown parameter '" + key + "' for statistic '" + typeStr + "'.");
            }
        }
        auto it_top_n = sc.params.find(std::string(config_keys::TOP_N));
        bool has_top_n = (it_top_n != sc.params.end());
        
        auto it_target_field = sc.params.find(std::string(config_keys::TARGET_FIELD));
        bool has_target_field = (it_target_field != sc.params.end());

        if (sc.type == StatisticType::TOP_N_FIELD_VALUES && !has_top_n) {
            errors.push_back("Statistic '" + typeStr + "' requires a 'top_n' parameter.");
        }
        if (sc.type == StatisticType::TOP_N_FIELD_VALUES || sc.type == StatisticType::TOP_MESSAGES) {
            validateOptionalPositiveIntParam<int>(sc, typeStr, std::string(config_keys::TOP_N), errors);
        }
        if (sc.type == StatisticType::TIME_BUCKET_HISTOGRAM || sc.type == StatisticType::MOVING_AVERAGE_RATE) {
            validateOptionalPositiveIntParam<int>(sc, typeStr, "bucket", errors);
        }
        if (sc.type == StatisticType::FIND_GAPS) {
            validateOptionalPositiveIntParam<long long>(sc, typeStr, "threshold_ms", errors);
        }

        if (sc.type == StatisticType::FIELD_VALUE_COUNT || sc.type == StatisticType::TOP_N_FIELD_VALUES) {
            if (!has_target_field) {
                errors.push_back("Statistic '" + typeStr + "' requires a 'target_field' parameter.");
            } else {
                const std::string& targetField = it_target_field->second;
                const auto normalizedTargetField = normalizeTargetFieldName(targetField);
                if (!normalizedTargetField) {
                    errors.push_back("Invalid 'target_field' value '" + targetField + "' for statistic '" + typeStr + "'.");
                } else if (*normalizedTargetField == "customFields") {
                    auto it_custom_field_key = sc.params.find(std::string(config_keys::CUSTOM_FIELD_KEY));
                    if (it_custom_field_key == sc.params.end()) {
                        errors.push_back("Statistic '" + typeStr + "' with target_field 'customFields' requires a 'custom_field_key' parameter.");
                    } else {
                        std::string trimmedCustomKey = it_custom_field_key->second;
                        stats::detail::trimInPlace(trimmedCustomKey);
                        if (trimmedCustomKey.empty()) {
                            errors.push_back("Statistic '" + typeStr + "': 'custom_field_key' parameter cannot be empty. Got '" + it_custom_field_key->second + "'.");
                        }
                    }
                } else if (sc.params.contains(std::string(config_keys::CUSTOM_FIELD_KEY))) {
                    errors.push_back("Statistic '" + typeStr + "': 'custom_field_key' needs the target_field 'customFields', not '" + targetField + "'.");
                }
            }
        }

        if (sc.type == StatisticType::PERCENTILE_STATS) {
            const auto field = sc.params.find("field");
            if (field == sc.params.end() || Utils::trim(field->second, " \t").empty()) {
                errors.push_back("Statistic 'PERCENTILE_STATS' requires a 'field' parameter.");
            }
            auto it_pct = sc.params.find("percentiles");
            if (it_pct != sc.params.end()) {
                std::vector<double> parsed;
                if (!stats::detail::parsePercentileList(it_pct->second, parsed)) {
                    errors.push_back("Statistic 'PERCENTILE_STATS' has invalid 'percentiles': "
                                     "expected a comma- or semicolon-separated list of numbers in (0, 100]. "
                                     "Use semicolons with --stats.");
                }
            }
        }
    }

    if (rootFilterExpression) {
        if (auto res = rootFilterExpression->validate(); !res) {
            errors.push_back("Invalid 'rootFilterExpression': " + res.error().message);
        }
    }

    return errors;
}
