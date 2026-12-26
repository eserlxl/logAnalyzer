// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "filter/condition_evaluation.h"
#include "filter/expression.h"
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
#include <limits>

namespace filter {

namespace detail {

struct AutoText {};

using PreparedAutoValue = std::variant<
    AutoText,
    Utils::SemanticVersion,
    Utils::IpAddress,
    FilterNumber,
    bool>;

struct PreparedInSet {
    std::vector<std::string> values;
    std::vector<LogLevel> levels;
};

struct PreparedCondition {
    std::optional<ErrorCode::Result<PreparedInSet>> inSet;
    std::optional<FilterNumber> number;
    std::optional<bool> boolean;
    std::optional<ErrorCode::Result<std::chrono::system_clock::time_point>> datetime;
    std::optional<Utils::IpAddress> ipAddress;
    std::optional<Utils::SemanticVersion> version;
    std::optional<ErrorCode::Result<LogLevel>> logLevel;
    std::optional<ErrorCode::Result<std::regex>> regex;
    std::optional<PreparedAutoValue> autoValue;
};

std::partial_ordering compareNumbers(const FilterNumber& field, const FilterNumber& value) {
    return std::visit([](auto a, auto b) -> std::partial_ordering {
        if constexpr (std::is_integral_v<decltype(a)> && std::is_integral_v<decltype(b)>) {
            if (std::cmp_less(a, b)) return std::partial_ordering::less;
            if (std::cmp_greater(a, b)) return std::partial_ordering::greater;
            return std::partial_ordering::equivalent;
        } else {
            if (!std::isfinite(a) || !std::isfinite(b)) return std::partial_ordering::unordered;
            const long double left = a;
            const long double right = b;
            // JSON decimals have double precision even when field text is parsed as long double.
            constexpr long double tolerance = 4 * std::numeric_limits<double>::epsilon();
            if (std::abs(left - right) <= tolerance * std::max(std::abs(left), std::abs(right))) {
                return std::partial_ordering::equivalent;
            }
            return left <=> right;
        }
    }, field, value);
}

} // namespace detail

namespace {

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

template <typename T>
ErrorCode::Result<bool> compareValues(const T& field, const T& value, FilterOperator op) {
    switch (op) {
        case FilterOperator::EQUALS: return field == value;
        case FilterOperator::NOT_EQUALS: return field != value;
        case FilterOperator::GREATER_THAN: return field > value;
        case FilterOperator::LESS_THAN: return field < value;
        case FilterOperator::GREATER_THAN_OR_EQUAL: return field >= value;
        case FilterOperator::LESS_THAN_OR_EQUAL: return field <= value;
        default: return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid relational operator."));
    }
}

FilterValueType comparisonType(const FilterCondition& cond) {
    if (cond.field == LogEntryField::LEVEL &&
        (cond.valueType == FilterValueType::STRING || cond.valueType == FilterValueType::AUTO) &&
        (cond.op == FilterOperator::EQUALS_I || cond.op == FilterOperator::NOT_EQUALS_I)) {
        return FilterValueType::LOG_LEVEL;
    }
    return cond.valueType;
}

detail::PreparedAutoValue classifyAutoConstant(const std::string& condValue) {
    if (auto version = Utils::parseSemanticVersion(condValue)) return std::move(*version);
    if (auto address = Utils::parseIpAddress(condValue)) return *address;
    if (auto number = detail::parseFilterNumber(condValue)) return *number;
    if (auto boolean = detail::parseFilterBool(condValue, false)) return *boolean;
    return detail::AutoText{};
}

ErrorCode::Result<bool> matchRegex(const FilterCondition& cond, const detail::PreparedCondition* prepared,
                                  const std::string& fieldValue, const std::string& condValue) {
    if (cond.compiledRegex) return std::regex_search(fieldValue, *cond.compiledRegex);
    if (prepared && prepared->regex) {
        if (!*prepared->regex) return std::unexpected(prepared->regex->error());
        return std::regex_search(fieldValue, **prepared->regex);
    }

    try {
        auto flags = cond.caseSensitive ? std::regex::ECMAScript : std::regex::ECMAScript | std::regex::icase;
        return std::regex_search(fieldValue, std::regex(condValue, flags));
    } catch (const std::regex_error& e) {
        return std::unexpected(ErrorCode::Error(Code::InvalidRegex, std::string("Invalid regex in condition: ") + e.what()));
    }
}

ErrorCode::Result<bool> compareText(const FilterCondition& cond, const detail::PreparedCondition* prepared,
                                    const std::string& fieldValue, const std::string& condValue) {
    switch (cond.op) {
        case FilterOperator::EQUALS: return cond.caseSensitive ? (fieldValue == condValue) : Utils::caseInsensitiveEquals(fieldValue, condValue);
        case FilterOperator::EQUALS_I: return Utils::caseInsensitiveEquals(fieldValue, condValue);
        case FilterOperator::NOT_EQUALS: return cond.caseSensitive ? (fieldValue != condValue) : !Utils::caseInsensitiveEquals(fieldValue, condValue);
        case FilterOperator::NOT_EQUALS_I: return !Utils::caseInsensitiveEquals(fieldValue, condValue);
        case FilterOperator::LESS_THAN:
        case FilterOperator::GREATER_THAN:
        case FilterOperator::LESS_THAN_OR_EQUAL:
        case FilterOperator::GREATER_THAN_OR_EQUAL: {
            if (cond.caseSensitive) return compareOrder(fieldValue <=> condValue, cond.op);
            const auto order = std::lexicographical_compare_three_way(
                fieldValue.begin(), fieldValue.end(), condValue.begin(), condValue.end(),
                [](char a, char b) {
                    return static_cast<unsigned char>(Utils::asciiToLower(a)) <=>
                           static_cast<unsigned char>(Utils::asciiToLower(b));
                });
            return compareOrder(order, cond.op);
        }
        case FilterOperator::CONTAINS: return cond.caseSensitive ? (fieldValue.find(condValue) != std::string::npos) : Utils::caseInsensitiveSearch(fieldValue, condValue);
        case FilterOperator::CONTAINS_I: return Utils::caseInsensitiveSearch(fieldValue, condValue);
        case FilterOperator::NOT_CONTAINS: return cond.caseSensitive ? (fieldValue.find(condValue) == std::string::npos) : !Utils::caseInsensitiveSearch(fieldValue, condValue);
        case FilterOperator::NOT_CONTAINS_I: return !Utils::caseInsensitiveSearch(fieldValue, condValue);
        case FilterOperator::STARTS_WITH: return cond.caseSensitive ? fieldValue.starts_with(condValue) : Utils::caseInsensitiveStarts(fieldValue, condValue);
        case FilterOperator::STARTS_WITH_I: return Utils::caseInsensitiveStarts(fieldValue, condValue);
        case FilterOperator::ENDS_WITH: return cond.caseSensitive ? fieldValue.ends_with(condValue) : Utils::caseInsensitiveEnds(fieldValue, condValue);
        case FilterOperator::ENDS_WITH_I: return Utils::caseInsensitiveEnds(fieldValue, condValue);
        case FilterOperator::REGEX: return matchRegex(cond, prepared, fieldValue, condValue);
        default: return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid operator for STRING type."));
    }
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
        case LogEntryField::STRUCTURED_FIELD: return entry.structuredData;
        case LogEntryField::CUSTOM:
            if (cond.customField) {
                auto it = entry.customFields.find(*cond.customField);
                if (it != entry.customFields.end()) return it->second;
            }
            return std::nullopt;
        default: return std::nullopt;
    }
}

namespace {

ErrorCode::Result<std::chrono::system_clock::time_point> parseConditionTime(const FilterCondition& cond,
                                                                           const std::string& text) {
    return cond.datetimeFormat ? Utils::parseTimeWithFormats(text, {*cond.datetimeFormat}) : Utils::parseTime(text);
}

ErrorCode::Result<bool> evaluateConditionImpl(const FilterCondition& cond,
                                              const detail::PreparedCondition* prepared,
                                              const LogEntry& entry) {
    // --- Presence Checks ---
    if (cond.op == FilterOperator::IS_PRESENT || cond.op == FilterOperator::IS_NOT_NULL) {
        return getFieldValue(entry, cond).has_value();
    }
    if (cond.op == FilterOperator::IS_ABSENT || cond.op == FilterOperator::IS_NULL) {
        return !getFieldValue(entry, cond).has_value();
    }

    const auto* timestamp = std::get_if<std::chrono::system_clock::time_point>(&cond.value);
    if (timestamp && cond.field == LogEntryField::TIMESTAMP) {
        if (!entry.timestamp) return false;
        return compareOrder(*entry.timestamp <=> *timestamp, cond.op);
    }

    // If field is absent, all other operators evaluate to false.
    auto fieldValueOpt = getFieldValue(entry, cond);
    if (!fieldValueOpt) {
        return false;
    }
    const std::string& fieldValue = *fieldValueOpt;

    const auto compareFieldTime = [&](std::chrono::system_clock::time_point time) -> ErrorCode::Result<bool> {
        const auto fieldTime = parseConditionTime(cond, fieldValue);
        if (!fieldTime) return std::unexpected(fieldTime.error());
        return compareOrder(*fieldTime <=> time, cond.op);
    };
    if (timestamp) return compareFieldTime(*timestamp);

    // --- Set Operations (IN / NOT_IN) ---
    if (cond.op == FilterOperator::IN || cond.op == FilterOperator::NOT_IN) {
        if (prepared && prepared->inSet) {
            if (!*prepared->inSet) return std::unexpected(prepared->inSet->error());
            const auto& set = prepared->inSet->value();
            bool found = false;
            if (cond.field == LogEntryField::LEVEL) {
                found = std::ranges::any_of(set.levels, [&](LogLevel level) {
                    return entry.level == level;
                });
            } else {
                found = std::ranges::any_of(set.values, [&](const auto& val) {
                    return cond.caseSensitive ? (fieldValue == val) : Utils::caseInsensitiveEquals(fieldValue, val);
                });
            }
            return (cond.op == FilterOperator::IN) ? found : !found;
        }

        const std::vector<std::string>* valueSet = std::get_if<std::vector<std::string>>(&cond.value);
        std::vector<std::string> parsedValues;

        if (!valueSet) {
            if (const std::string* valStr = std::get_if<std::string>(&cond.value)) {
                auto parsed = detail::parseInValues(*valStr);
                if (!parsed) return std::unexpected(parsed.error());
                parsedValues = std::move(*parsed);
                valueSet = &parsedValues;
            } else {
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Value for IN/NOT_IN must be an array."));
            }
        }
        
        const bool found = std::ranges::any_of(*valueSet, [&](const auto& val) {
            if (cond.field == LogEntryField::LEVEL) {
                const auto level = detail::parseFilterLevel(val);
                return level && entry.level == *level;
            }
            return cond.caseSensitive ? (fieldValue == val) : Utils::caseInsensitiveEquals(fieldValue, val);
        });
        return (cond.op == FilterOperator::IN) ? found : !found;
    }

    const auto compareNumber = [&](const detail::FilterNumber& number) -> ErrorCode::Result<bool> {
        auto field = detail::parseFilterNumber(fieldValue);
        if (!field) {
            if (cond.valueType == FilterValueType::AUTO) return cond.op == FilterOperator::NOT_EQUALS;
            return std::unexpected(ErrorCode::Error(Code::ConversionError,
                "Field value is not a valid " + toString(cond.valueType) + ": " + fieldValue));
        }
        const auto order = detail::compareNumbers(*field, number);
        if (order == std::partial_ordering::unordered) return false;
        return compareOrder(order, cond.op);
    };

    return std::visit([&](auto&& condValue) -> ErrorCode::Result<bool> {
        using T = std::decay_t<decltype(condValue)>;

        if constexpr (std::is_same_v<T, int64_t>) {
            return compareNumber(condValue);
        }
        else if constexpr (std::is_same_v<T, double>) {
            return compareNumber(detail::filterNumberFromFloat(condValue));
        }
        else if constexpr (std::is_same_v<T, bool>) {
            auto fieldBool = detail::parseFilterBool(fieldValue, cond.valueType != FilterValueType::AUTO);
            if (cond.valueType == FilterValueType::AUTO) {
                if (cond.op == FilterOperator::EQUALS) return fieldBool == condValue;
                if (cond.op == FilterOperator::NOT_EQUALS) return fieldBool != condValue;
                if (detail::isRelationalOperator(cond.op)) return false;
            }
            if (!fieldBool) return false;

            switch (cond.op) {
                case FilterOperator::EQUALS: return *fieldBool == condValue;
                case FilterOperator::NOT_EQUALS: return *fieldBool != condValue;
                default: return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid operator for BOOL type."));
            }
        }
        // These types still require parsing the field value at evaluation time, but the condition value is a string.
        else if constexpr (std::is_same_v<T, std::string>) {
             switch (comparisonType(cond)) {
                case FilterValueType::STRING:
                    return compareText(cond, prepared, fieldValue, condValue);

                case FilterValueType::INT:
                case FilterValueType::DOUBLE: {
                    const auto condNum = prepared ? prepared->number
                        : (cond.valueType == FilterValueType::INT
                               ? detail::parseFilterInteger(condValue)
                               : detail::parseFilterNumber(condValue));
                    if (!condNum) {
                        return std::unexpected(ErrorCode::Error(Code::ConversionError,
                            "Condition value is not a valid " + toString(cond.valueType) + ": " + condValue));
                    }
                    return compareNumber(*condNum);
                }

                case FilterValueType::BOOL: {
                    auto fieldBool = detail::parseFilterBool(fieldValue, true);
                    const auto condBool = prepared ? prepared->boolean : detail::parseFilterBool(condValue, true);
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
                    const auto condTime = (prepared && prepared->datetime)
                        ? *prepared->datetime
                        : parseConditionTime(cond, condValue);
                    if (!condTime) return std::unexpected(condTime.error());
                    if (cond.field == LogEntryField::TIMESTAMP) {
                        return compareOrder(*entry.timestamp <=> *condTime, cond.op);
                    }
                    return compareFieldTime(*condTime);
                }

                case FilterValueType::IP_ADDRESS: {
                    auto fieldIp = Utils::parseIpAddress(fieldValue);
                    if (!fieldIp) return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Field value is not a valid IP address: " + fieldValue));
                    const auto condIp = prepared ? prepared->ipAddress : Utils::parseIpAddress(condValue);
                    if (!condIp) return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Condition value is not a valid IP address: " + condValue));
                    return compareValues(*fieldIp, *condIp, cond.op);
                }

                case FilterValueType::VERSION: {
                    auto fieldVer = Utils::parseSemanticVersion(fieldValue);
                    if (!fieldVer) {
                        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Field value is not a valid Semantic Version: " + fieldValue));
                    }
                    const auto condVer = prepared ? prepared->version : Utils::parseSemanticVersion(condValue);
                    if (!condVer) {
                        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Condition value is not a valid Semantic Version: " + condValue));
                    }
                    return compareValues(*fieldVer, *condVer, cond.op);
                }
                
                case FilterValueType::LOG_LEVEL: {
                    auto fieldLevel = cond.field == LogEntryField::LEVEL ? entry.level : Utils::stringToLogLevel(fieldValue);
                    const auto condLevel = (prepared && prepared->logLevel)
                        ? *prepared->logLevel
                        : detail::parseFilterLevel(condValue);
                    if (!condLevel) return std::unexpected(condLevel.error());
                    if (cond.field == LogEntryField::LEVEL) {
                        if (cond.op == FilterOperator::EQUALS_I) return entry.level == *condLevel;
                        if (cond.op == FilterOperator::NOT_EQUALS_I) return entry.level != *condLevel;
                    }
                    return compareOrder(detail::compareLogLevel(fieldLevel, *condLevel), cond.op);
                }

                case FilterValueType::REGEX: {
                    auto matched = matchRegex(cond, prepared, fieldValue, condValue);
                    if (!matched) return matched;
                    const bool negative = cond.op == FilterOperator::NOT_EQUALS || cond.op == FilterOperator::NOT_EQUALS_I ||
                                          cond.op == FilterOperator::NOT_CONTAINS || cond.op == FilterOperator::NOT_CONTAINS_I;
                    return negative ? !*matched : *matched;
                }

                case FilterValueType::AUTO: {
                    if (!detail::isRelationalOperator(cond.op)) return compareText(cond, prepared, fieldValue, condValue);

                    std::optional<detail::PreparedAutoValue> localAuto;
                    const detail::PreparedAutoValue* autoVal = nullptr;
                    if (prepared && prepared->autoValue) {
                        autoVal = &(*prepared->autoValue);
                    } else {
                        localAuto = classifyAutoConstant(condValue);
                        autoVal = &(*localAuto);
                    }

                    if (const auto* version = std::get_if<Utils::SemanticVersion>(autoVal)) {
                        auto field = Utils::parseSemanticVersion(fieldValue);
                        return field ? compareValues(*field, *version, cond.op) : cond.op == FilterOperator::NOT_EQUALS;
                    }
                    if (const auto* address = std::get_if<Utils::IpAddress>(autoVal)) {
                        auto field = Utils::parseIpAddress(fieldValue);
                        return field ? compareValues(*field, *address, cond.op) : cond.op == FilterOperator::NOT_EQUALS;
                    }
                    if (const auto* number = std::get_if<detail::FilterNumber>(autoVal)) {
                        return compareNumber(*number);
                    }
                    if (const auto* boolean = std::get_if<bool>(autoVal)) {
                        auto field = detail::parseFilterBool(fieldValue, false);
                        if (cond.op == FilterOperator::EQUALS) return field == *boolean;
                        if (cond.op == FilterOperator::NOT_EQUALS) return field != *boolean;
                        return false;
                    }
                    return compareText(cond, prepared, fieldValue, condValue);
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

} // namespace

namespace detail {

std::shared_ptr<const PreparedCondition> prepareCondition(const FilterCondition& cond) {
    auto prepared = std::make_shared<PreparedCondition>();

    if (cond.op == FilterOperator::IS_PRESENT || cond.op == FilterOperator::IS_NOT_NULL ||
        cond.op == FilterOperator::IS_ABSENT || cond.op == FilterOperator::IS_NULL) {
        return prepared;
    }

    if (cond.op == FilterOperator::IN || cond.op == FilterOperator::NOT_IN) {
        std::vector<std::string> values;
        if (const auto* vec = std::get_if<std::vector<std::string>>(&cond.value)) {
            values = *vec;
        } else if (const auto* valStr = std::get_if<std::string>(&cond.value)) {
            auto parsed = detail::parseInValues(*valStr);
            if (!parsed) {
                prepared->inSet = std::unexpected(parsed.error());
                return prepared;
            }
            values = std::move(*parsed);
        } else {
            prepared->inSet = std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Value for IN/NOT_IN must be an array."));
            return prepared;
        }

        PreparedInSet set;
        if (cond.field == LogEntryField::LEVEL) {
            set.levels.reserve(values.size());
            for (const auto& val : values) {
                if (auto level = detail::parseFilterLevel(val)) {
                    set.levels.push_back(*level);
                }
            }
        }
        set.values = std::move(values);
        prepared->inSet = std::move(set);
        return prepared;
    }

    const auto* condValue = std::get_if<std::string>(&cond.value);
    if (!condValue) {
        return prepared;
    }

    if (!cond.compiledRegex && (cond.op == FilterOperator::REGEX || cond.valueType == FilterValueType::REGEX)) {
        try {
            auto flags = cond.caseSensitive ? std::regex::ECMAScript : std::regex::ECMAScript | std::regex::icase;
            prepared->regex = std::regex(*condValue, flags);
        } catch (const std::regex_error& e) {
            prepared->regex = std::unexpected(ErrorCode::Error(Code::InvalidRegex, std::string("Invalid regex in condition: ") + e.what()));
        }
    }

    switch (comparisonType(cond)) {
        case FilterValueType::INT:
            prepared->number = detail::parseFilterInteger(*condValue);
            break;
        case FilterValueType::DOUBLE:
            prepared->number = detail::parseFilterNumber(*condValue);
            break;
        case FilterValueType::BOOL:
            prepared->boolean = detail::parseFilterBool(*condValue, true);
            break;
        case FilterValueType::DATETIME:
            prepared->datetime = parseConditionTime(cond, *condValue);
            break;
        case FilterValueType::IP_ADDRESS:
            prepared->ipAddress = Utils::parseIpAddress(*condValue);
            break;
        case FilterValueType::VERSION:
            prepared->version = Utils::parseSemanticVersion(*condValue);
            break;
        case FilterValueType::LOG_LEVEL:
            prepared->logLevel = detail::parseFilterLevel(*condValue);
            break;
        case FilterValueType::AUTO:
            if (detail::isRelationalOperator(cond.op)) {
                prepared->autoValue = classifyAutoConstant(*condValue);
            }
            break;
        default:
            break;
    }

    return prepared;
}

ErrorCode::Result<bool> evaluatePreparedCondition(const FilterCondition& cond,
                                                  const PreparedCondition& prepared,
                                                  const LogEntry& entry) {
    return evaluateConditionImpl(cond, &prepared, entry);
}

} // namespace detail

ErrorCode::Result<bool> evaluateCondition(const FilterCondition& cond, const LogEntry& entry) {
    return evaluateConditionImpl(cond, nullptr, entry);
}

} // namespace filter
