// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "filter/condition_evaluation.h"
#include "filter/enum_string_conversions.h"
#include "utils/core.h"
#include "utils/time.h"
#include "utils/string.h"
#include "utils/version.h"
#include "utils/ip_address.h"
#include <algorithm>
#include <compare>
#include <utility>
#include <regex>
#include <chrono>
#include <cmath>
#include <nlohmann/json.hpp>
#include <sstream>

namespace filter {

namespace {
// Helper to convert string_view to bool
std::optional<bool> stringToBool(std::string_view s) {
    if (s.empty()) return std::nullopt;
    if (Utils::caseInsensitiveEquals(s, "true") || s == "1" || Utils::caseInsensitiveEquals(s, "t") || Utils::caseInsensitiveEquals(s, "yes")) return true;
    if (Utils::caseInsensitiveEquals(s, "false") || s == "0" || Utils::caseInsensitiveEquals(s, "f") || Utils::caseInsensitiveEquals(s, "no")) return false;
    return std::nullopt;
}

// Robust floating-point comparison
bool areAlmostEqual(long double a, long double b) {
    if (!std::isfinite(a) || !std::isfinite(b)) return false;
    if (a == b) return true;

    long double diff = std::fabsl(a - b);
    
    // For numbers close to zero, rely on an absolute epsilon.
    // DBL_EPSILON is too small for many cases. A value like 1e-9 is a common choice.
    constexpr long double absoluteEpsilon = 1e-9L;
    if (diff < absoluteEpsilon) return true;

    // For larger numbers, use a relative epsilon.
    return diff <= absoluteEpsilon * std::max(std::fabsl(a), std::fabsl(b));
}

ErrorCode::Result<bool> compareOrder(std::partial_ordering order, FilterOperator op) {
    switch (op) {
        case FilterOperator::EQUALS: return order == 0;
        case FilterOperator::NOT_EQUALS: return order != 0;
        case FilterOperator::GREATER_THAN: return order > 0;
        case FilterOperator::LESS_THAN: return order < 0;
        case FilterOperator::GREATER_THAN_OR_EQUAL: return order >= 0;
        case FilterOperator::LESS_THAN_OR_EQUAL: return order <= 0;
        default: return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid relational operator."));
    }
}

ErrorCode::Result<bool> compareNumbers(const detail::FilterNumber& field, const detail::FilterNumber& value,
                                       FilterOperator op) {
    return std::visit([op](auto a, auto b) -> ErrorCode::Result<bool> {
        if constexpr (std::is_integral_v<decltype(a)> && std::is_integral_v<decltype(b)>) {
            if (std::cmp_less(a, b)) return compareOrder(std::partial_ordering::less, op);
            if (std::cmp_greater(a, b)) return compareOrder(std::partial_ordering::greater, op);
            return compareOrder(std::partial_ordering::equivalent, op);
        } else {
            if (!std::isfinite(a) || !std::isfinite(b)) return false;
            if (areAlmostEqual(a, b)) return compareOrder(std::partial_ordering::equivalent, op);
            return compareOrder(static_cast<long double>(a) <=> static_cast<long double>(b), op);
        }
    }, field, value);
}

} // namespace

std::optional<std::string> getFieldValue(const LogEntry& entry, const FilterCondition& cond) {
    switch (cond.field) {
        case LogEntryField::ID: return entry.id.has_value() ? std::optional(std::to_string(*entry.id)) : std::nullopt;
        case LogEntryField::TIMESTAMP: return entry.timestamp.has_value() ? std::optional(Utils::formatTimestamp(*entry.timestamp)) : std::nullopt;
        case LogEntryField::LEVEL: return Utils::logLevelToString(entry.level);
        case LogEntryField::SOURCE_FILE: return entry.sourceFile;
        case LogEntryField::LINE_NUMBER: return entry.sourceLineNumber.has_value() ? std::optional(std::to_string(*entry.sourceLineNumber)) : std::nullopt;
        case LogEntryField::THREAD_ID: return entry.threadId;
        case LogEntryField::MESSAGE: return entry.message;
        case LogEntryField::MODULE: return entry.module;
        case LogEntryField::HOST: return entry.host;
        case LogEntryField::CUSTOM:
            if (cond.customField) {
                auto it = entry.customFields.find(*cond.customField);
                if (it != entry.customFields.end()) return it->second;
            }
            return std::nullopt;
        default: return std::nullopt;
    }
}

ErrorCode::Result<bool> evaluateCondition(const FilterCondition& cond, const LogEntry& entry) {
    if (const auto* timestamp = std::get_if<std::chrono::system_clock::time_point>(&cond.value)) {
        if (!entry.timestamp) return false;
        return compareOrder(*entry.timestamp <=> *timestamp, cond.op);
    }

    auto fieldValueOpt = getFieldValue(entry, cond);

    // --- Presence Checks ---
    if (cond.op == FilterOperator::IS_PRESENT || cond.op == FilterOperator::IS_NOT_NULL) {
        return fieldValueOpt.has_value();
    }
    if (cond.op == FilterOperator::IS_ABSENT || cond.op == FilterOperator::IS_NULL) {
        return !fieldValueOpt.has_value();
    }

    // If field is absent, all other operators evaluate to false.
    if (!fieldValueOpt) {
        return false;
    }
    const std::string& fieldValue = *fieldValueOpt;

    // --- Set Operations (IN / NOT_IN) ---
    if (cond.op == FilterOperator::IN || cond.op == FilterOperator::NOT_IN) {
        const std::vector<std::string>* valueSet = std::get_if<std::vector<std::string>>(&cond.value);
        std::vector<std::string> parsedValues;

        if (!valueSet) {
            const std::string* valStr = std::get_if<std::string>(&cond.value);
            if (valStr) {
                try {
                    auto j = nlohmann::json::parse(*valStr);
                    if (j.is_array()) {
                        for (const auto& element : j) {
                            if (element.is_string()) parsedValues.push_back(element.get<std::string>());
                            else if (element.is_number_integer()) parsedValues.push_back(element.dump());
                            else if (element.is_number()) {
                                std::ostringstream oss;
                                oss << std::defaultfloat << element.get<double>();
                                parsedValues.push_back(oss.str());
                            }
                            else if (element.is_boolean()) parsedValues.push_back(element.get<bool>() ? "true" : "false");
                            else return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid type in 'value' array for IN/NOT_IN."));
                        }
                        valueSet = &parsedValues;
                    } else {
                        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Value for IN/NOT_IN must be an array."));
                    }
                } catch (...) {
                    return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Value for IN/NOT_IN must be a valid JSON array string or a vector of strings."));
                }
            } else {
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Value for IN/NOT_IN must be an array."));
            }
        }
        
        const bool found = std::ranges::any_of(*valueSet, [&](const auto& val) {
            if (cond.field == LogEntryField::LEVEL) {
                const auto level = Utils::stringToLogLevel(val);
                return entry.level == level &&
                       (level != LogLevel::UNKNOWN || Utils::caseInsensitiveEquals(val, "UNKNOWN"));
            }
            return cond.caseSensitive ? (fieldValue == val) : Utils::caseInsensitiveEquals(fieldValue, val);
        });
        return (cond.op == FilterOperator::IN) ? found : !found;
    }


    // --- Typed Evaluations ---
    // The visitor pattern allows us to handle the typed `cond.value` from the variant.
    return std::visit([&](auto&& condValue) -> ErrorCode::Result<bool> {
        using T = std::decay_t<decltype(condValue)>;

        // These types compare against the pre-parsed cond.value
        if constexpr (std::is_same_v<T, int64_t> || std::is_same_v<T, double>) {
            auto fieldNum = detail::parseFilterNumber(fieldValue);
            if (!fieldNum) return false;
            if constexpr (std::is_same_v<T, int64_t>) {
                return compareNumbers(*fieldNum, condValue, cond.op);
            } else {
                return compareNumbers(*fieldNum, detail::filterNumberFromFloat(condValue), cond.op);
            }
        }
        else if constexpr (std::is_same_v<T, bool>) {
            auto fieldBool = stringToBool(fieldValue);
            if (!fieldBool.has_value()) return false;

            switch (cond.op) {
                case FilterOperator::EQUALS: return *fieldBool == condValue;
                case FilterOperator::NOT_EQUALS: return *fieldBool != condValue;
                default: return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid operator for BOOL type."));
            }
        }
        // These types still require parsing the field value at evaluation time, but the condition value is a string.
        else if constexpr (std::is_same_v<T, std::string>) {
             switch (cond.valueType) {
                case FilterValueType::STRING:
                    switch (cond.op) {
                        case FilterOperator::EQUALS: return cond.caseSensitive ? (fieldValue == condValue) : Utils::caseInsensitiveEquals(fieldValue, condValue);
                        case FilterOperator::EQUALS_I: return Utils::caseInsensitiveEquals(fieldValue, condValue);
                        case FilterOperator::NOT_EQUALS: return cond.caseSensitive ? (fieldValue != condValue) : !Utils::caseInsensitiveEquals(fieldValue, condValue);
                        case FilterOperator::NOT_EQUALS_I: return !Utils::caseInsensitiveEquals(fieldValue, condValue);
                        case FilterOperator::CONTAINS: return cond.caseSensitive ? (fieldValue.find(condValue) != std::string::npos) : Utils::caseInsensitiveSearch(fieldValue, condValue);
                        case FilterOperator::CONTAINS_I: return Utils::caseInsensitiveSearch(fieldValue, condValue);
                        case FilterOperator::NOT_CONTAINS: return cond.caseSensitive ? (fieldValue.find(condValue) == std::string::npos) : !Utils::caseInsensitiveSearch(fieldValue, condValue);
                        case FilterOperator::NOT_CONTAINS_I: return !Utils::caseInsensitiveSearch(fieldValue, condValue);
                        case FilterOperator::STARTS_WITH: return cond.caseSensitive ? fieldValue.starts_with(condValue) : Utils::caseInsensitiveStarts(fieldValue, condValue);
                        case FilterOperator::STARTS_WITH_I: return Utils::caseInsensitiveStarts(fieldValue, condValue);
                        case FilterOperator::ENDS_WITH: return cond.caseSensitive ? fieldValue.ends_with(condValue) : Utils::caseInsensitiveEnds(fieldValue, condValue);
                        case FilterOperator::ENDS_WITH_I: return Utils::caseInsensitiveEnds(fieldValue, condValue);
                        case FilterOperator::REGEX: {
                            std::regex re;
                            if (cond.compiledRegex) {
                                re = *cond.compiledRegex;
                            } else {
                                try {
                                    auto flags = cond.caseSensitive ? std::regex::ECMAScript : std::regex::ECMAScript | std::regex::icase;
                                    re = std::regex(condValue, flags);
                                } catch (const std::regex_error& e) {
                                    return std::unexpected(ErrorCode::Error(Code::InvalidRegex, std::string("Invalid regex in condition: ") + e.what()));
                                }
                            }
                            return std::regex_search(fieldValue, re);
                        }
                        default: return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid operator for STRING type."));
                    }
                
                case FilterValueType::INT:
                case FilterValueType::DOUBLE: {
                    auto fieldNum = detail::parseFilterNumber(fieldValue);
                    auto condNum = cond.valueType == FilterValueType::INT
                        ? detail::parseFilterInteger(condValue)
                        : detail::parseFilterNumber(condValue);
                    const auto type = toString(cond.valueType);
                    if (!fieldNum) {
                        return std::unexpected(ErrorCode::Error(Code::ConversionError, "Field value is not a valid " + type + ": " + fieldValue));
                    }
                    if (!condNum) {
                        return std::unexpected(ErrorCode::Error(Code::ConversionError, "Condition value is not a valid " + type + ": " + condValue));
                    }
                    return compareNumbers(*fieldNum, *condNum, cond.op);
                }

                case FilterValueType::BOOL: {
                    auto fieldBool = stringToBool(fieldValue);
                    auto condBool = stringToBool(condValue);
                    if (!fieldBool.has_value()) {
                         return std::unexpected(ErrorCode::Error(Code::ConversionError, "Field value is not a valid BOOL: " + fieldValue));
                    }
                    if (!condBool.has_value()) {
                         return std::unexpected(ErrorCode::Error(Code::ConversionError, "Condition value is not a valid BOOL: " + condValue));
                    }

                    switch (cond.op) {
                        case FilterOperator::EQUALS: return *fieldBool == *condBool;
                        case FilterOperator::NOT_EQUALS: return *fieldBool != *condBool;
                        default: return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid operator for BOOL type."));
                    }
                }

                case FilterValueType::DATETIME: {
                    auto formats = cond.datetimeFormat.has_value() ? std::vector<std::string>{*cond.datetimeFormat} : std::vector<std::string>{};
                    auto condTime = Utils::parseTimeWithFormats(condValue, formats);
                    if (!condTime) return std::unexpected(condTime.error());
                    if (cond.field == LogEntryField::TIMESTAMP) {
                        return compareOrder(*entry.timestamp <=> *condTime, cond.op);
                    }
                    auto fieldTime = Utils::parseTimeWithFormats(fieldValue, formats);
                    if (!fieldTime) return std::unexpected(fieldTime.error());
                    return compareOrder(*fieldTime <=> *condTime, cond.op);
                }

                case FilterValueType::IP_ADDRESS: {
                    auto fieldIp = Utils::parseIpAddress(fieldValue);
                    if (!fieldIp) return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Field value is not a valid IP address: " + fieldValue));
                    auto condIp = Utils::parseIpAddress(condValue);
                    if (!condIp) return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Condition value is not a valid IP address: " + condValue));
                    switch (cond.op) {
                        case FilterOperator::EQUALS: return *fieldIp == *condIp;
                        case FilterOperator::NOT_EQUALS: return *fieldIp != *condIp;
                        case FilterOperator::GREATER_THAN: return *fieldIp > *condIp;
                        case FilterOperator::LESS_THAN: return *fieldIp < *condIp;
                        case FilterOperator::GREATER_THAN_OR_EQUAL: return *fieldIp >= *condIp;
                        case FilterOperator::LESS_THAN_OR_EQUAL: return *fieldIp <= *condIp;
                        default: return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid operator for IP_ADDRESS type."));
                    }
                }

                case FilterValueType::VERSION: {
                    auto fieldVer = Utils::parseSemanticVersion(fieldValue);
                    if (!fieldVer) {
                        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Field value is not a valid Semantic Version: " + fieldValue));
                    }
                    auto condVer = Utils::parseSemanticVersion(condValue);
                    if (!condVer) {
                        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Condition value is not a valid Semantic Version: " + condValue));
                    }
                    switch (cond.op) {
                        case FilterOperator::EQUALS: return (*fieldVer == *condVer);
                        case FilterOperator::NOT_EQUALS: return (*fieldVer != *condVer);
                        case FilterOperator::GREATER_THAN: return (*fieldVer > *condVer);
                        case FilterOperator::LESS_THAN: return (*fieldVer < *condVer);
                        case FilterOperator::GREATER_THAN_OR_EQUAL: return (*fieldVer >= *condVer);
                        case FilterOperator::LESS_THAN_OR_EQUAL: return (*fieldVer <= *condVer);
                        default: return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid operator for VERSION type."));
                    }
                }
                
                case FilterValueType::LOG_LEVEL: {
                    auto fieldLevel = Utils::stringToLogLevel(fieldValue);
                    auto condLevel = Utils::stringToLogLevel(condValue);
                    // This comparison relies on the underlying enum integer values.
                    switch (cond.op) {
                        case FilterOperator::EQUALS: return fieldLevel == condLevel;
                        case FilterOperator::NOT_EQUALS: return fieldLevel != condLevel;
                        case FilterOperator::GREATER_THAN: return fieldLevel > condLevel;
                        case FilterOperator::LESS_THAN: return fieldLevel < condLevel;
                        case FilterOperator::GREATER_THAN_OR_EQUAL: return fieldLevel >= condLevel;
                        case FilterOperator::LESS_THAN_OR_EQUAL: return fieldLevel <= condLevel;
                        default: return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid operator for LOG_LEVEL type."));
                    }
                }
                
                case FilterValueType::REGEX: {
                    std::regex re;
                    if (cond.compiledRegex) {
                        re = *cond.compiledRegex;
                    } else {
                        try {
                            auto flags = cond.caseSensitive ? std::regex::ECMAScript : std::regex::ECMAScript | std::regex::icase;
                            re = std::regex(condValue, flags);
                        } catch (const std::regex_error& e) {
                            return std::unexpected(ErrorCode::Error(Code::InvalidRegex, std::string("Invalid regex in condition: ") + e.what()));
                        }
                    }
                    return std::regex_search(fieldValue, re);
                }

                case FilterValueType::AUTO: {
                    // Try version comparison heuristically
                    auto condVer = Utils::parseSemanticVersion(condValue);
                    auto fieldVer = Utils::parseSemanticVersion(std::string(fieldValue));
                    if (condVer && fieldVer) {
                        switch (cond.op) {
                            case FilterOperator::EQUALS: return *fieldVer == *condVer;
                            case FilterOperator::NOT_EQUALS: return *fieldVer != *condVer;
                            case FilterOperator::GREATER_THAN: return *fieldVer > *condVer;
                            case FilterOperator::LESS_THAN: return *fieldVer < *condVer;
                            case FilterOperator::GREATER_THAN_OR_EQUAL: return *fieldVer >= *condVer;
                            case FilterOperator::LESS_THAN_OR_EQUAL: return *fieldVer <= *condVer;
                            default: break;
                        }
                    }
                    // Try IP address comparison heuristically
                    auto condIp = Utils::parseIpAddress(condValue);
                    auto fieldIp = Utils::parseIpAddress(std::string(fieldValue));
                    if (condIp && fieldIp) {
                        switch (cond.op) {
                            case FilterOperator::EQUALS: return *fieldIp == *condIp;
                            case FilterOperator::NOT_EQUALS: return *fieldIp != *condIp;
                            default: break;
                        }
                    }
                    if (auto condNum = detail::parseFilterNumber(condValue)) {
                        if (auto fieldNum = detail::parseFilterNumber(fieldValue)) {
                            if (auto result = compareNumbers(*fieldNum, *condNum, cond.op)) return result;
                        }
                    }
                    // Try BOOL inference
                    auto bVal = stringToBool(condValue);
                    if (bVal) {
                        auto fBVal = stringToBool(fieldValue);
                        if (fBVal) {
                            switch (cond.op) {
                                case FilterOperator::EQUALS: return *fBVal == *bVal;
                                case FilterOperator::NOT_EQUALS: return *fBVal != *bVal;
                                default: break;
                            }
                        }
                    }
                    // Fallback to STRING comparison (covers all string operators)
                    switch (cond.op) {
                        case FilterOperator::EQUALS: return cond.caseSensitive ? (fieldValue == condValue) : Utils::caseInsensitiveEquals(fieldValue, condValue);
                        case FilterOperator::EQUALS_I: return Utils::caseInsensitiveEquals(fieldValue, condValue);
                        case FilterOperator::NOT_EQUALS: return cond.caseSensitive ? (fieldValue != condValue) : !Utils::caseInsensitiveEquals(fieldValue, condValue);
                        case FilterOperator::NOT_EQUALS_I: return !Utils::caseInsensitiveEquals(fieldValue, condValue);
                        case FilterOperator::CONTAINS: return cond.caseSensitive ? (fieldValue.find(condValue) != std::string::npos) : Utils::caseInsensitiveSearch(fieldValue, condValue);
                        case FilterOperator::CONTAINS_I: return Utils::caseInsensitiveSearch(fieldValue, condValue);
                        case FilterOperator::NOT_CONTAINS: return cond.caseSensitive ? (fieldValue.find(condValue) == std::string::npos) : !Utils::caseInsensitiveSearch(fieldValue, condValue);
                        case FilterOperator::NOT_CONTAINS_I: return !Utils::caseInsensitiveSearch(fieldValue, condValue);
                        case FilterOperator::STARTS_WITH: return cond.caseSensitive ? fieldValue.starts_with(condValue) : Utils::caseInsensitiveStarts(fieldValue, condValue);
                        case FilterOperator::STARTS_WITH_I: return Utils::caseInsensitiveStarts(fieldValue, condValue);
                        case FilterOperator::ENDS_WITH: return cond.caseSensitive ? fieldValue.ends_with(condValue) : Utils::caseInsensitiveEnds(fieldValue, condValue);
                        case FilterOperator::ENDS_WITH_I: return Utils::caseInsensitiveEnds(fieldValue, condValue);
                        case FilterOperator::REGEX: {
                            std::regex re;
                            try {
                                auto flags = cond.caseSensitive ? std::regex::ECMAScript : std::regex::ECMAScript | std::regex::icase;
                                re = std::regex(condValue, flags);
                            } catch (const std::regex_error& e) {
                                return std::unexpected(ErrorCode::Error(Code::InvalidRegex, std::string("Invalid regex in condition: ") + e.what()));
                            }
                            return std::regex_search(fieldValue, re);
                        }
                        default: return cond.caseSensitive ? (fieldValue == condValue) : Utils::caseInsensitiveEquals(fieldValue, condValue);
                    }
                }
                
                default:
                    return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Unsupported value type for string-based comparison."));
             }
        }
        else if constexpr (std::is_same_v<T, std::monostate> || std::is_same_v<T, std::vector<std::string>>) {
            // These are handled earlier (presence checks, IN operator)
             return std::unexpected(ErrorCode::Error(Code::Unexpected, "Should not be reached."));
        }
        
        return false; // Should be unreachable
    }, cond.value);
}

} // namespace filter
