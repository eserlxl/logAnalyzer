// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include <string>
#include <optional>
#include <variant>
#include <vector>
#include <regex>
#include <charconv>
#include <cmath>
#include <chrono>
#include <compare>
#include <limits>
#include <nlohmann/json.hpp>
#include "core/error.h"
#include "core/log/types.h"
#include "filter/types.h"
#include "filter/enum_string_conversions.h"
#include "filter/json_utils.h"
#include "utils/core.h"
#include "utils/string.h"
#include "utils/ip_address.h"
#include "utils/version.h"
#include "utils/time.h"

namespace filter {

namespace detail {

using FilterNumber = std::variant<int64_t, uint64_t, long double>;

inline std::optional<FilterNumber> parseFilterInteger(std::string_view text) {
    if (text.empty()) return std::nullopt;
    const auto end = text.data() + text.size();
    if (text.front() == '-') {
        int64_t value;
        const auto [ptr, ec] = std::from_chars(text.data(), end, value);
        if (ec == std::errc{} && ptr == end) return value;
    } else {
        uint64_t value;
        const auto [ptr, ec] = std::from_chars(text.data(), end, value);
        if (ec == std::errc{} && ptr == end) return value;
    }
    return std::nullopt;
}

inline FilterNumber filterNumberFromFloat(long double value) {
    // For long double a cast is many times faster than a call of std::trunc.
    if (value >= 0 && value < 0x1p64L) {
        if (const auto whole = static_cast<uint64_t>(value); whole == value) return whole;
    } else if (value < 0 && value >= -0x1p63L) {
        if (const auto whole = static_cast<int64_t>(value); whole == value) return whole;
    }
    return value;
}

inline std::optional<FilterNumber> parseFilterNumber(std::string_view text) {
    text = Utils::withoutPlus(text);
    if (text.empty()) return std::nullopt;
    if (auto integer = parseFilterInteger(text)) return integer;

    long double value;
    const auto end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end || !std::isfinite(value)) return std::nullopt;
    return filterNumberFromFloat(value);
}

inline bool isRelationalOperator(FilterOperator op) {
    return op == FilterOperator::EQUALS || op == FilterOperator::NOT_EQUALS ||
           op == FilterOperator::GREATER_THAN || op == FilterOperator::LESS_THAN ||
           op == FilterOperator::GREATER_THAN_OR_EQUAL || op == FilterOperator::LESS_THAN_OR_EQUAL;
}

inline bool isLevelComparison(LogEntryField field, FilterOperator op) {
    return field == LogEntryField::LEVEL &&
           (isRelationalOperator(op) || op == FilterOperator::EQUALS_I || op == FilterOperator::NOT_EQUALS_I);
}

inline bool isCaseInsensitiveOperator(FilterOperator op) {
    return op == FilterOperator::EQUALS_I || op == FilterOperator::NOT_EQUALS_I ||
           op == FilterOperator::CONTAINS_I || op == FilterOperator::NOT_CONTAINS_I ||
           op == FilterOperator::STARTS_WITH_I || op == FilterOperator::ENDS_WITH_I;
}

inline std::string customFieldMismatch(const std::string& field) {
    return "'customField' needs the field \"CUSTOM\", not \"" + field + "\".";
}

// Refuses an operator that the type cannot apply: it would fail for every entry.
inline ErrorCode::Result<void> validateOperator(FilterValueType type, FilterOperator op) {
    const bool equality = op == FilterOperator::EQUALS || op == FilterOperator::NOT_EQUALS;
    const bool equalityIgnoringCase = op == FilterOperator::EQUALS_I || op == FilterOperator::NOT_EQUALS_I;
    bool fits = isRelationalOperator(op);
    switch (type) {
        case FilterValueType::AUTO:
        case FilterValueType::STRING: fits = true; break;
        case FilterValueType::UNKNOWN: fits = false; break;
        case FilterValueType::BOOL: fits = equality; break;
        case FilterValueType::LOG_LEVEL: fits = fits || equalityIgnoringCase; break;
        case FilterValueType::REGEX:
            fits = equality || equalityIgnoringCase || op == FilterOperator::REGEX ||
                   op == FilterOperator::CONTAINS || op == FilterOperator::NOT_CONTAINS ||
                   op == FilterOperator::CONTAINS_I || op == FilterOperator::NOT_CONTAINS_I;
            break;
        default: break;
    }
    if (fits) return {};
    return std::unexpected(ErrorCode::Error(Code::InvalidArgument,
        "Invalid operator for " + toString(type) + ": " + toString(op)));
}

inline std::optional<bool> parseFilterBool(std::string_view text, bool allowAliases) {
    if (Utils::caseInsensitiveEquals(text, "true")) return true;
    if (Utils::caseInsensitiveEquals(text, "false")) return false;
    if (allowAliases) {
        if (text == "1" || Utils::caseInsensitiveEquals(text, "t") || Utils::caseInsensitiveEquals(text, "yes")) return true;
        if (text == "0" || Utils::caseInsensitiveEquals(text, "f") || Utils::caseInsensitiveEquals(text, "no")) return false;
    }
    return std::nullopt;
}

inline ErrorCode::Result<LogLevel> parseFilterLevel(const std::string& text) {
    const auto level = Utils::stringToLogLevel(text);
    if (level == LogLevel::UNKNOWN && !Utils::caseInsensitiveEquals(text, "UNKNOWN")) {
        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Unknown log level: " + text));
    }
    return level;
}

inline ErrorCode::Result<std::vector<std::string>> parseInValues(const nlohmann::json& array) {
    if (!array.is_array()) {
        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Operator IN/NOT_IN requires an array value."));
    }
    std::vector<std::string> values;
    values.reserve(array.size());
    for (const auto& element : array) {
        if (element.is_string()) values.push_back(element.get<std::string>());
        else if (element.is_number() || element.is_boolean()) values.push_back(element.dump());
        else return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid type in 'value' array for IN/NOT_IN."));
    }
    return values;
}

ErrorCode::Result<std::vector<std::string>> parseInValues(const std::string& text);

inline std::partial_ordering compareLogLevel(LogLevel entryLevel, LogLevel reference) {
    if ((entryLevel == LogLevel::UNKNOWN) != (reference == LogLevel::UNKNOWN)) {
        return std::partial_ordering::unordered;
    }
    return entryLevel <=> reference;
}

inline constexpr auto timestampFormat = "%Y-%m-%d %H:%M:%S";
inline constexpr auto savedTimeFormat = "%Y-%m-%dT%H:%M:%SZ";

} // namespace detail

struct FilterCondition {
    using ValueVariant = std::variant<std::monostate, std::string, int64_t, double, bool, std::vector<std::string>,
                                      std::chrono::system_clock::time_point>;

    LogEntryField field = LogEntryField::UNKNOWN;
    FilterOperator op = FilterOperator::EQUALS;
    ValueVariant value;
    FilterValueType valueType = FilterValueType::STRING;
    bool caseSensitive = false;
    std::optional<std::string> datetimeFormat;
    std::optional<std::string> customField;
    std::optional<std::regex> compiledRegex;
    std::string compiledPattern; // The text that compiledRegex was built from

    FilterCondition() = default;

    // Public constructor
    FilterCondition(LogEntryField f, FilterOperator o, ValueVariant v, FilterValueType vt, bool cs = false,
                    std::optional<std::string> dtFormat = std::nullopt, std::optional<std::string> cf = std::nullopt)
        : field(f), op(o), value(std::move(v)), valueType(vt), caseSensitive(cs),
          datetimeFormat(std::move(dtFormat)), customField(std::move(cf)) {}

    // Factory methods
    static ErrorCode::Result<FilterCondition> createString(LogEntryField field, FilterOperator op, std::string value, bool caseSensitive = false) {
        if (field == LogEntryField::CUSTOM) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Use createCustomString for CUSTOM fields."));
        }
        return checked(FilterCondition(field, op, std::move(value), FilterValueType::STRING, caseSensitive));
    }

    static ErrorCode::Result<FilterCondition> createTyped(LogEntryField field, FilterOperator op, std::string value, FilterValueType type, bool caseSensitive = false) {
        if (field == LogEntryField::CUSTOM) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Use createCustomTyped for CUSTOM fields."));
        }
        if (type == FilterValueType::DATETIME) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Use createDatetime for DATETIME valueType."));
        }
        return checked(FilterCondition(field, op, std::move(value), type, caseSensitive));
    }

    static ErrorCode::Result<FilterCondition> createCustomString(std::string customField, FilterOperator op, std::string value, bool caseSensitive = false) {
        if (customField.empty()) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Custom field name cannot be empty."));
        }
        return checked(FilterCondition(LogEntryField::CUSTOM, op, std::move(value), FilterValueType::STRING, caseSensitive, std::nullopt, std::move(customField)));
    }

    static ErrorCode::Result<FilterCondition> createCustomTyped(std::string customField, FilterOperator op, std::string value, FilterValueType type, bool caseSensitive = false) {
        if (customField.empty()) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Custom field name cannot be empty."));
        }
        return checked(FilterCondition(LogEntryField::CUSTOM, op, std::move(value), type, caseSensitive, std::nullopt, std::move(customField)));
    }

    static ErrorCode::Result<FilterCondition> createDatetime(LogEntryField field, FilterOperator op, std::string value, std::string format) {
        if (field == LogEntryField::CUSTOM) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Use createCustomDatetime for CUSTOM fields."));
        }
        if (format.empty()) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "datetimeFormat cannot be empty for DATETIME type."));
        }
        return checked(FilterCondition(field, op, std::move(value), FilterValueType::DATETIME, false, std::move(format)));
    }

    static ErrorCode::Result<FilterCondition> createCustomDatetime(std::string customField, FilterOperator op, std::string value, std::string format) {
        if (customField.empty()) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Custom field name cannot be empty."));
        }
        return checked(FilterCondition(LogEntryField::CUSTOM, op, std::move(value), FilterValueType::DATETIME, false, std::move(format), std::move(customField)));
    }

    static ErrorCode::Result<FilterCondition> createSet(LogEntryField field, FilterOperator op, std::vector<std::string> values) {
        if (op != FilterOperator::IN && op != FilterOperator::NOT_IN) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "createSet requires IN or NOT_IN."));
        }
        return checked(FilterCondition(field, op, std::move(values), FilterValueType::STRING));
    }

    static ErrorCode::Result<FilterCondition> checked(FilterCondition fc) {
        if (auto result = fc.validate(); !result) return std::unexpected(result.error());
        if (fc.op == FilterOperator::IN || fc.op == FilterOperator::NOT_IN) {
            if (const auto* text = std::get_if<std::string>(&fc.value)) {
                fc.value = *detail::parseInValues(*text); // validate() has read this list without an error.
            }
        }
        return fc;
    }

    std::regex::flag_type regexFlags() const {
        return caseSensitive && !detail::isCaseInsensitiveOperator(op)
            ? std::regex::ECMAScript : std::regex::ECMAScript | std::regex::icase;
    }

    // The pattern and the letter case setting can change after compileRegex().
    bool isCompiled(const std::string& pattern) const {
        return compiledRegex && compiledPattern == pattern && compiledRegex->flags() == regexFlags();
    }

    ErrorCode::Result<void> compileRegex() {
        const auto* pattern = std::get_if<std::string>(&value);
        if (!pattern) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Value for REGEX operator must be a string pattern."));
        }
        try {
            compiledRegex = Utils::compileRegex(*pattern, regexFlags());
            compiledPattern = *pattern;
        } catch (const std::regex_error& e) {
            return std::unexpected(ErrorCode::Error(Code::InvalidRegex, "Invalid regex pattern '" + *pattern + "': " + e.what()));
        }
        return {};
    }

    FilterValueType comparisonType() const {
        // The JSON reader and the query parser store the type here; a condition built in code can hold AUTO.
        if (valueType != FilterValueType::AUTO) return valueType;
        if (datetimeFormat) return FilterValueType::DATETIME; // Only times have a format.
        if (detail::isLevelComparison(field, op)) return FilterValueType::LOG_LEVEL;
        return field == LogEntryField::TIMESTAMP && detail::isRelationalOperator(op) ? FilterValueType::DATETIME : valueType;
    }

    ErrorCode::Result<void> validate() const {
        const bool hasKey = customField && !customField->empty();
        if (field == LogEntryField::CUSTOM && !hasKey) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Custom field name cannot be empty."));
        }
        if (field != LogEntryField::CUSTOM && hasKey) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, detail::customFieldMismatch(Utils::logEntryFieldToString(field))));
        }
        if (field == LogEntryField::RAW) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "RAW is a field of exports only."));
        }
        if (field == LogEntryField::UNKNOWN) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "FilterCondition has an unrecognized field."));
        }
        if (valueType == FilterValueType::UNKNOWN) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Unrecognized value_type: UNKNOWN"));
        }
        const auto* text = std::get_if<std::string>(&value);
        if (op == FilterOperator::IN || op == FilterOperator::NOT_IN) {
            auto* values = std::get_if<std::vector<std::string>>(&value);
            std::vector<std::string> parsed;
            if (text) {
                auto result = detail::parseInValues(*text);
                if (!result) return std::unexpected(result.error());
                parsed = std::move(*result);
                values = &parsed;
            }
            if (!values) {
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Value for IN/NOT_IN must be an array."));
            }
            if (field == LogEntryField::LEVEL) {
                for (const auto& name : *values) {
                    if (auto level = detail::parseFilterLevel(name); !level) {
                        if (!text) return std::unexpected(level.error());
                        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, level.error().message + " in " + *text));
                    }
                }
            }
            return {};
        }
        if (op == FilterOperator::IS_PRESENT || op == FilterOperator::IS_ABSENT ||
            op == FilterOperator::IS_NULL || op == FilterOperator::IS_NOT_NULL) {
            // Whoever writes false wants the opposite of what the operator selects.
            if (value != ValueVariant(false) && !(text && *text == "false")) return {};
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument,
                                                    toString(op) + " takes no value. Use the opposite operator instead of false."));
        }
        const bool automaticBool = valueType == FilterValueType::AUTO && std::holds_alternative<bool>(value);
        if (auto result = detail::validateOperator(automaticBool ? FilterValueType::BOOL : comparisonType(), op); !result) return result;
        if (valueType == FilterValueType::DATETIME) {
            if (!datetimeFormat && std::holds_alternative<std::chrono::system_clock::time_point>(value)) return {};
            if (!datetimeFormat || datetimeFormat->empty()) {
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "DATETIME value_type requires a non-empty 'datetimeFormat'."));
            }
            if (text && !Utils::parseTimeWithFormats(*text, {*datetimeFormat})) {
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Failed to parse datetime value: " + *text));
            }
        }
        if (valueType == FilterValueType::AUTO && comparisonType() == FilterValueType::DATETIME) {
            if (!text && !std::holds_alternative<std::chrono::system_clock::time_point>(value)) {
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Timestamp must be a string or a time."));
            }
            if (text) {
                const auto time = datetimeFormat ? Utils::parseTimeWithFormats(*text, {*datetimeFormat}) : Utils::parseTime(*text);
                if (!time) return std::unexpected(ErrorCode::Error(Code::InvalidArgument, time.error().message));
            }
        }
        if (text && comparisonType() == FilterValueType::LOG_LEVEL) {
            if (auto level = detail::parseFilterLevel(*text); !level) return std::unexpected(level.error());
        }
        if (text && valueType == FilterValueType::IP_ADDRESS && !Utils::parseIpAddress(*text)) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid IP address: " + *text));
        }
        if (text && valueType == FilterValueType::VERSION && !Utils::parseSemanticVersion(*text)) {
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid semantic version: " + *text));
        }
        if (valueType == FilterValueType::INT && !std::holds_alternative<int64_t>(value)) {
            if (!text || !detail::parseFilterInteger(*text)) {
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument,
                    text ? "Type mismatch: value '" + *text + "' is not a valid integer." : "Expected an integer value."));
            }
        }
        if (valueType == FilterValueType::DOUBLE && !std::holds_alternative<int64_t>(value)) {
            const auto* number = std::get_if<double>(&value);
            if (number && !std::isfinite(*number)) {
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid float value: " + std::to_string(*number)));
            }
            if (!number && (!text || !detail::parseFilterNumber(*text))) {
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument,
                    text ? "Invalid float value: " + *text : "Expected a numeric value."));
            }
        }
        if (valueType == FilterValueType::BOOL && !std::holds_alternative<bool>(value)) {
            if (!text || !detail::parseFilterBool(*text, true)) {
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument,
                    text ? "Invalid boolean value: " + *text : "Expected a boolean value."));
            }
        }
        return {};
    }
};

// --- JSON Serialization ---

inline void to_json(nlohmann::json& j, const FilterCondition& fc) {
    j = nlohmann::json::object();
    if (fc.field == LogEntryField::CUSTOM && fc.customField) {
        if (Utils::stringToLogEntryField(*fc.customField) == LogEntryField::UNKNOWN) {
            j["field"] = *fc.customField;
        } else {
            j["field"] = "CUSTOM";
            j["customField"] = *fc.customField;
        }
    } else {
        j["field"] = Utils::logEntryFieldToString(fc.field);
    }
    
    j["op"] = toString(fc.op);
    
    if (fc.op != FilterOperator::IS_PRESENT && fc.op != FilterOperator::IS_ABSENT && fc.op != FilterOperator::IS_NULL && fc.op != FilterOperator::IS_NOT_NULL) {
        std::visit([&](auto&& arg) {
            using T = std::decay_t<decltype(arg)>;
            if constexpr (std::is_same_v<T, std::monostate>) {
                j["value"] = nullptr;
            } else if constexpr (std::is_same_v<T, std::chrono::system_clock::time_point>) {
                j["value"] = Utils::format_iso8601(arg);
                // The format of another field is for the text of that field. It can be too coarse for this time.
                const bool ownFormat = fc.datetimeFormat && fc.field != LogEntryField::TIMESTAMP;
                j["datetimeFormat"] = ownFormat ? *fc.datetimeFormat : detail::savedTimeFormat;
            } else {
                j["value"] = arg;
            }
        }, fc.value);
    }

    j["value_type"] = toString(fc.valueType);
    j["caseSensitive"] = fc.caseSensitive;
    if (fc.datetimeFormat && !std::holds_alternative<std::chrono::system_clock::time_point>(fc.value)) {
        j["datetimeFormat"] = *fc.datetimeFormat;
    }
}

inline ErrorCode::Result<void> from_json(const nlohmann::json& j, FilterCondition& fc, const std::string& path = "/") {
    using namespace FilterJsonUtils;
    std::string current_path = path;
    // Reset before loading so reused conditions do not retain stale fields.
    fc = FilterCondition{};

    if (!j.is_object()) {
        return std::unexpected(makeError(Code::InvalidArgument, "FilterCondition must be a JSON object.", current_path, ""));
    }
    if (auto keys = refuseUnknownKeys(j, {"field", "customField", "op", "value_type", "caseSensitive", "datetimeFormat", "value"},
                                      "FilterCondition", current_path); !keys) {
        return keys;
    }

    auto fieldStrRes = getRequired<std::string>(j, "field", current_path);
    if (!fieldStrRes) return std::unexpected(fieldStrRes.error());
    std::string fieldStr = *fieldStrRes;

    fc.field = Utils::stringToLogEntryField(fieldStr);
    if (j.contains("customField")) {
        auto custom = getRequired<std::string>(j, "customField", current_path);
        if (!custom) return std::unexpected(custom.error());
        if (custom->empty()) {
            return std::unexpected(makeError(Code::InvalidArgument, "Custom field name cannot be empty.", current_path, "customField"));
        }
        if (!Utils::caseInsensitiveEquals(fieldStr, "CUSTOM") && fieldStr != *custom) {
            return std::unexpected(makeError(Code::InvalidArgument, detail::customFieldMismatch(fieldStr), current_path, "customField"));
        }
        fc.field = LogEntryField::CUSTOM;
        fc.customField = std::move(*custom);
    } else if (fc.field == LogEntryField::UNKNOWN) {
        if (fieldStr.empty()) {
            return std::unexpected(makeError(Code::InvalidArgument, "Field name cannot be empty.", current_path, "field"));
        }
        fc.field = LogEntryField::CUSTOM;
        fc.customField = fieldStr; 
    }

    auto opStrRes = getRequired<std::string>(j, "op", current_path);
    if (!opStrRes) return std::unexpected(opStrRes.error());
    auto opOpt = fromStringToFilterOperator(*opStrRes);
    if (!opOpt) {
        return std::unexpected(makeError(Code::InvalidArgument, "Unrecognized operator: " + *opStrRes, current_path, "op"));
    }
    fc.op = *opOpt;

    // value_type: defaults to AUTO when omitted; accepts string or integer
    if (j.contains("value_type") && !j.at("value_type").is_null()) {
        if (j.at("value_type").is_string()) {
            auto vtStr = j.at("value_type").get<std::string>();
            auto typeOpt = fromStringToFilterValueType(vtStr);
            if (!typeOpt || *typeOpt == FilterValueType::UNKNOWN) {
                return std::unexpected(makeError(Code::InvalidArgument, "Unrecognized value_type: " + vtStr, current_path, "value_type"));
            }
            fc.valueType = *typeOpt;
        } else if (j.at("value_type").is_number_integer()) {
            // An unsigned number above the signed range turns negative here, so one check covers both.
            const auto vtInt = j.at("value_type").get<int64_t>();
            if (vtInt <= 0 || vtInt > static_cast<int64_t>(FilterValueType::LOG_LEVEL) ||
                toString(static_cast<FilterValueType>(vtInt)) == "UNKNOWN_VALUE_TYPE") {
                return std::unexpected(makeError(Code::InvalidArgument, "Invalid integer for 'value_type'.", current_path, "value_type"));
            }
            fc.valueType = static_cast<FilterValueType>(vtInt);
        } else {
            return std::unexpected(makeError(Code::InvalidArgument, "'value_type' must be a string or an integer.", current_path, "value_type"));
        }
    } else {
        fc.valueType = FilterValueType::AUTO;
    }

    auto caseSensitiveRes = getOptional<bool>(j, "caseSensitive", current_path);
    if (!caseSensitiveRes) return std::unexpected(caseSensitiveRes.error());
    fc.caseSensitive = caseSensitiveRes->value_or(false);

    auto datetimeFormatRes = getOptional<std::string>(j, "datetimeFormat", current_path);
    if (!datetimeFormatRes) return std::unexpected(datetimeFormatRes.error());
    fc.datetimeFormat = std::move(*datetimeFormatRes);

    // If operator is presence/absence, no value is needed.
    if (fc.op == FilterOperator::IS_PRESENT || fc.op == FilterOperator::IS_ABSENT || fc.op == FilterOperator::IS_NULL || fc.op == FilterOperator::IS_NOT_NULL) {
        if (j.contains("value") && (j.at("value") == false || j.at("value") == "false")) fc.value = false;
        if (auto result = fc.validate(); !result) {
            return std::unexpected(makeError(result.error().code, result.error().message, current_path,
                                             std::holds_alternative<bool>(fc.value) ? "value" : "customField"));
        }
        return {};
    }

    // Value is required for all other operators
    if (!j.contains("value")) {
        return std::unexpected(makeError(Code::InvalidArgument, "Missing required key: 'value'", current_path, "value"));
    }
    const auto& valJson = j.at("value");
    const bool wideInteger = valJson.is_number_unsigned() &&
                             valJson.get<uint64_t>() > static_cast<uint64_t>(std::numeric_limits<int64_t>::max());

    if (fc.datetimeFormat || detail::isLevelComparison(fc.field, fc.op)) fc.valueType = fc.comparisonType();

    // --- Pre-computation and Type-safe Value Parsing ---
    FilterValueType targetType = fc.valueType;
    if (valJson.is_boolean() && detail::isRelationalOperator(fc.op) && fc.comparisonType() == FilterValueType::AUTO) {
        targetType = FilterValueType::BOOL;
    }

    // Skip single value parsing for IN/NOT_IN as it will be handled separately
    const bool isSet = fc.op == FilterOperator::IN || fc.op == FilterOperator::NOT_IN;
    if (!isSet) {
        if (auto result = detail::validateOperator(targetType, fc.op); !result) {
            return std::unexpected(makeError(result.error().code, result.error().message, current_path, "op"));
        }
        switch (targetType) {
            case FilterValueType::STRING:
                if (valJson.is_string()) {
                    fc.value = valJson.get<std::string>();
                } else {
                    return std::unexpected(makeError(Code::InvalidArgument, "Type mismatch: value for STRING must be a string.", current_path, "value"));
                }
                break;
            case FilterValueType::INT:
                if (wideInteger) {
                    fc.value = valJson.dump();
                } else if (valJson.is_number_integer()) {
                    fc.value = valJson.get<int64_t>();
                } else if (valJson.is_string()) {
                    fc.value = valJson.get<std::string>();
                } else {
                    return std::unexpected(makeError(Code::InvalidArgument, "Type mismatch: value for INT must be an integer or string.", current_path, "value"));
                }
                break;
            case FilterValueType::DOUBLE:
                if (wideInteger) {
                    fc.value = valJson.dump();
                } else if (valJson.is_number_integer()) {
                    fc.value = valJson.get<int64_t>();
                } else if (valJson.is_number()) {
                    fc.value = valJson.get<double>();
                } else if (valJson.is_string()) {
                    fc.value = valJson.get<std::string>();
                } else {
                    return std::unexpected(makeError(Code::InvalidArgument, "Type mismatch: value for DOUBLE must be a number or string.", current_path, "value"));
                }
                break;
            case FilterValueType::BOOL:
                if (valJson.is_boolean()) {
                    fc.value = valJson.get<bool>();
                } else if (valJson.is_string()) {
                    const auto text = valJson.get<std::string>();
                    auto parsed = detail::parseFilterBool(text, true);
                    if (!parsed) return std::unexpected(makeError(Code::InvalidArgument, "Invalid boolean value: " + text, current_path, "value"));
                    fc.value = *parsed;
                } else {
                    return std::unexpected(makeError(Code::InvalidArgument, "Type mismatch: value for BOOL must be a boolean or string.", current_path, "value"));
                }
                break;
            case FilterValueType::DATETIME: {
                if (!valJson.is_string() && !valJson.is_number_integer()) {
                    return std::unexpected(makeError(Code::InvalidArgument, "Type mismatch: value for DATETIME must be a string or integer.", current_path, "value"));
                }
                if (!fc.datetimeFormat || fc.datetimeFormat->empty()) {
                    return std::unexpected(makeError(Code::InvalidArgument, "DATETIME value_type requires a non-empty 'datetimeFormat'.", current_path, "datetimeFormat"));
                }
                auto text = valJson.is_string() ? valJson.get<std::string>() : valJson.dump();
                if (fc.field == LogEntryField::TIMESTAMP) {
                    auto timestamp = Utils::parseTimeWithFormats(text, {*fc.datetimeFormat});
                    if (!timestamp) {
                        return std::unexpected(makeError(Code::InvalidArgument, "Failed to parse datetime value: " + text, current_path, "value"));
                    }
                    fc.value = *timestamp;
                } else if (const auto saved = Utils::parseTimeWithFormats(text, {detail::savedTimeFormat});
                           saved && !Utils::parseTimeWithFormats(text, {*fc.datetimeFormat})) {
                    fc.value = *saved;
                } else {
                    fc.value = std::move(text);
                }
                break;
            }
            case FilterValueType::LOG_LEVEL:
            case FilterValueType::VERSION:
            case FilterValueType::IP_ADDRESS:
            case FilterValueType::REGEX:
                if (!valJson.is_string()) return std::unexpected(makeError(Code::InvalidArgument, "Type mismatch: value for " + toString(targetType) + " must be a string.", current_path, "value"));
                fc.value = valJson.get<std::string>();
                break;
            case FilterValueType::AUTO:
                if (fc.field == LogEntryField::TIMESTAMP && detail::isRelationalOperator(fc.op)) {
                    if (!valJson.is_string() && !valJson.is_number_integer()) {
                        return std::unexpected(makeError(Code::InvalidArgument, "Timestamp must be a string or integer.", current_path, "value"));
                    }
                    auto text = valJson.is_string() ? valJson.get<std::string>() : valJson.dump();
                    // With a sign, eight digits are no date: a number counts seconds.
                    if (!valJson.is_string() && text.size() == 8 && text.front() != '-') text.insert(0, 1, '+');
                    auto timestamp = Utils::parseTime(text);
                    if (!timestamp) return std::unexpected(makeError(Code::InvalidArgument, timestamp.error().message, current_path, "value"));
                    fc.valueType = FilterValueType::DATETIME;
                    fc.datetimeFormat = detail::timestampFormat;
                    fc.value = *timestamp;
                } else if (fc.op != FilterOperator::REGEX &&
                           (wideInteger || (!detail::isRelationalOperator(fc.op) &&
                                            (valJson.is_number() || valJson.is_boolean())))) {
                    // Text operators compare text, and no alternative of the variant holds a wide integer.
                    // A number is no pattern: the dot of 4.5 would match any character.
                    fc.value = valJson.dump();
                } else if (valJson.is_number_integer()) {
                    fc.value = valJson.get<int64_t>();
                } else if (valJson.is_number()) {
                    fc.value = valJson.get<double>();
                } else if (valJson.is_string()) {
                    fc.value = valJson.get<std::string>();
                } else {
                    return std::unexpected(makeError(Code::InvalidArgument, "Unsupported value type for AUTO deduction", current_path, "value"));
                }
                break;
            case FilterValueType::UNKNOWN: break; // Refused above.
        }
    } else {
        auto values = detail::parseInValues(valJson);
        if (!values) return std::unexpected(makeError(values.error().code, values.error().message, current_path, "value"));
        fc.value = std::move(*values);
    }

    if (auto result = fc.validate(); !result) {
        return std::unexpected(makeError(result.error().code, result.error().message, current_path, "value"));
    }

    // --- Pre-compile Regex ---
    if (fc.op == FilterOperator::REGEX || (fc.valueType == FilterValueType::REGEX && !isSet)) {
        if (auto result = fc.compileRegex(); !result) {
            return std::unexpected(makeError(result.error().code, result.error().message, current_path, "value"));
        }
    }

    return {}; // Success
}

} // namespace filter
