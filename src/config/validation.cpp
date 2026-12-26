// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "config/settings.h"
#include "config/utils.h"
#include "stats/helpers.h"
#include <charconv>
#include <map>
#include <regex>
#include <set>
#include <string_view>
#include <optional>

using stats::detail::normalizeTargetFieldName;

namespace {

template <typename T>
bool isStrictPositiveInteger(const std::string& value) {
    if (value.empty()) {
        return false;
    }
    T parsed = 0;
    const char* begin = value.data();
    const char* end = begin + value.size();
    auto [ptr, ec] = std::from_chars(begin, end, parsed);
    return ec == std::errc{} && ptr == end && parsed > 0;
}

template <typename T>
void validateOptionalPositiveIntParam(const StatisticConfig& sc,
                                      const std::string& typeStr,
                                      const std::string& paramName,
                                      std::vector<std::string>& errors) {
    auto it = sc.params.find(paramName);
    if (it == sc.params.end()) {
        return;
    }
    if (!isStrictPositiveInteger<T>(it->second)) {
        errors.push_back("Parameter '" + paramName + "' for statistic '" + typeStr +
                         "' has invalid value '" + it->second + "': must be a positive integer.");
    }
}

// The parameters that each statistic reads. Types that are not listed read none.
const std::map<StatisticType, std::set<std::string_view>> statisticParameters{
    {StatisticType::TOP_MESSAGES, {config_keys::TOP_N}},
    {StatisticType::FIELD_VALUE_COUNT, {config_keys::TARGET_FIELD, config_keys::CUSTOM_FIELD_KEY}},
    {StatisticType::TOP_N_FIELD_VALUES, {config_keys::TOP_N, config_keys::TARGET_FIELD, config_keys::CUSTOM_FIELD_KEY}},
    {StatisticType::TIME_BUCKET_HISTOGRAM, {"bucket"}},
    {StatisticType::MOVING_AVERAGE_RATE, {"bucket"}},
    {StatisticType::PERCENTILE_STATS, {"field", "percentiles"}},
    {StatisticType::FIND_GAPS, {"threshold_ms"}},
};

} // namespace

std::vector<std::string> LogAnalyzerSettings::validate() const {
    std::vector<std::string> errors;
    const auto isStrictInteger = [](const std::string& value) {
        if (value.empty()) {
            return false;
        }
        long long parsed = 0;
        const char* begin = value.data();
        const char* end = begin + value.size();
        auto [ptr, ec] = std::from_chars(begin, end, parsed);
        return ec == std::errc{} && ptr == end;
    };

    // Validate regex patterns
    try {
        std::regex re(lineParsePattern);
    } catch (const std::regex_error& e) {
        errors.push_back("Invalid regex pattern for 'lineParsePattern': " + std::string(e.what()));
    }

    if (logEntryStartPattern) {
        try {
            std::regex re(*logEntryStartPattern);
        } catch (const std::regex_error& e) {
            errors.push_back("Invalid regex pattern for 'logEntryStartPattern': " + std::string(e.what()));
        }
    }

    // Validate field mappings
    if (fieldMappings.empty()) {
        errors.push_back("'fieldMappings' cannot be empty for parsing to work.");
    }
    for (const auto& fm : fieldMappings) {
        if (!fm.groupIndex) {
            errors.push_back("FieldMapping is missing required 'groupIndex'.");
        } else if (*fm.groupIndex == 0) {
            errors.push_back("FieldMapping 'groupIndex' cannot be 0 (capture groups start at 1).");
        }
    }

    // Validate filter rules
    for (const auto& fr : filterRules) {
        if (fr.field == LogEntryField::UNKNOWN) {
            errors.push_back("FilterRule has an unrecognized field.");
        }

        // Validate value type for numeric operators
        if (fr.op == filter::FilterOperator::GREATER_THAN || fr.op == filter::FilterOperator::LESS_THAN ||
            fr.op == filter::FilterOperator::GREATER_THAN_OR_EQUAL || fr.op == filter::FilterOperator::LESS_THAN_OR_EQUAL ||
            fr.op == filter::FilterOperator::EQUALS || fr.op == filter::FilterOperator::NOT_EQUALS) // Also applies to EQUALS and NOT_EQUALS for numeric fields
        {
            if (fr.field == LogEntryField::ID || fr.field == LogEntryField::LINE_NUMBER)
            {
                if (!isStrictInteger(fr.value)) {
                    errors.push_back("FilterRule operator for field '" + Utils::logEntryFieldToString(fr.field) +
                                     "' requires a numeric value, but got '" + fr.value + "'.");
                }
            }
        }

        if (fr.op == filter::FilterOperator::REGEX) {
            try {
                std::regex re(fr.value);
            } catch (const std::regex_error& e) {
                errors.push_back("Invalid regex pattern in FilterRule: " + std::string(e.what()));
            }
        }
    }

    // Validate statistic configurations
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

        if (sc.type == StatisticType::TOP_N_FIELD_VALUES) {
            if (!has_top_n) {
                errors.push_back("Statistic '" + typeStr + "' requires a 'top_n' parameter.");
            } else {
                validateOptionalPositiveIntParam<int>(sc, typeStr, std::string(config_keys::TOP_N), errors);
            }
        }
        if (sc.type == StatisticType::TOP_MESSAGES) {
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
                }
            }
        }

        if (sc.type == StatisticType::PERCENTILE_STATS) {
            auto it_field = sc.params.find("field");
            if (it_field == sc.params.end()) {
                errors.push_back("Statistic 'PERCENTILE_STATS' requires a 'field' parameter.");
            } else {
                std::string trimmedField = it_field->second;
                stats::detail::trimInPlace(trimmedField);
                if (trimmedField.empty()) {
                    errors.push_back("Statistic 'PERCENTILE_STATS' requires a 'field' parameter.");
                }
            }
            auto it_pct = sc.params.find("percentiles");
            if (it_pct != sc.params.end()) {
                std::vector<double> parsed;
                if (!stats::detail::parsePercentileList(it_pct->second, parsed)) {
                    errors.push_back("Statistic 'PERCENTILE_STATS' has invalid 'percentiles': "
                                     "expected a comma- or semicolon-separated list of numbers in (0, 100].");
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
