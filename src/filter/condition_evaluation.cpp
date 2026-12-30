// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "filter/condition_evaluation.h"
#include "core/CaseInsensitiveLess.h"
#include "core/log/parser_utils.h"
#include "filter/expression.h"
#include "filter/enum_string_conversions.h"
#include "utils/core.h"
#include "utils/time.h"
#include "utils/string.h"
#include "utils/version.h"
#include "utils/ip_address.h"
#include "../utils/log_json.h"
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

struct PreparedAutoValue {
    std::string text; // Version tags and large integers still need the spelling of the bound.
    std::variant<AutoText, Utils::SemanticVersion, Utils::IpAddress, FilterNumber, bool> value;
};

struct PreparedInSet {
    std::vector<std::string> values; // Sorted for the letter case of the condition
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

ErrorCode::Result<std::vector<std::string>> parseInValues(const std::string& text) {
    auto result = parseInValues(Utils::parseLogJson(text));
    if (!result) {
        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, result.error().message + " Got " + text));
    }
    return result;
}

// Tells nearly equal integers apart. Any other text counts as equal.
static std::strong_ordering compareDigits(std::string_view field, std::string_view value) {
    const bool negative = field.starts_with('-');
    for (auto* text : {&field, &value}) {
        if (text->starts_with('-') || text->starts_with('+')) text->remove_prefix(1);
        if (text->empty() || text->find_first_not_of("0123456789") != std::string_view::npos) return std::strong_ordering::equal;
        text->remove_prefix(std::min(text->find_first_not_of('0'), text->size()));
    }
    const auto order = std::pair(field.size(), field) <=> std::pair(value.size(), value);
    return negative ? 0 <=> order : order;
}

std::partial_ordering compareNumbers(const FilterNumber& field, const FilterNumber& value,
                                     std::string_view fieldText, std::string_view valueText) {
    return std::visit([&](auto a, auto b) -> std::partial_ordering {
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
                return compareDigits(fieldText, valueText);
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

bool isTag(const std::string& text) {
    return text.starts_with('v') || text.starts_with('V');
}

// Ordering reads the version in a tag such as v1.10.0, while equality tells the spellings apart. In a tag, and in a value that
// is compared with one, missing parts are 0.
std::optional<Utils::SemanticVersion> parseVersion(const std::string& text, FilterOperator op, bool withTag) {
    if (op == FilterOperator::EQUALS || op == FilterOperator::NOT_EQUALS || !(isTag(text) || withTag)) {
        return Utils::parseSemanticVersion(text);
    }
    auto version = text.substr(isTag(text) ? 1 : 0);
    const auto end = std::min(version.find_first_not_of("0123456789."), version.size());
    for (auto dots = std::ranges::count(version.substr(0, end), '.'); dots < 2; ++dots) version.insert(end, ".0");
    return Utils::parseSemanticVersion(version);
}

detail::PreparedAutoValue classifyAutoConstant(const std::string& condValue, FilterOperator op) {
    const bool equality = op == FilterOperator::EQUALS || op == FilterOperator::NOT_EQUALS;
    detail::PreparedAutoValue bound{equality ? condValue : Utils::trim(condValue), {}};
    if (auto version = parseVersion(bound.text, op, false)) bound.value = std::move(*version);
    else if (auto address = Utils::parseIpAddress(bound.text)) bound.value = *address;
    else if (auto number = detail::parseFilterNumber(bound.text)) bound.value = *number;
    else if (equality) {
        if (auto boolean = detail::parseFilterBool(bound.text, false)) bound.value = *boolean;
    }
    return bound;
}

ErrorCode::Result<bool> matchRegex(const FilterCondition& cond, const detail::PreparedCondition* prepared,
                                  const std::string& fieldValue, const std::string& condValue) {
    if (cond.isCompiled(condValue)) return std::regex_search(fieldValue, *cond.compiledRegex);
    if (prepared && prepared->regex) {
        if (!*prepared->regex) return std::unexpected(prepared->regex->error());
        return std::regex_search(fieldValue, **prepared->regex);
    }

    try {
        return std::regex_search(fieldValue, Utils::compileRegex(condValue, cond.regexFlags()));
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

// The type parsers take string references, so borrow the original string whenever possible.
const std::string* fieldText(const LogEntry& entry, const FilterCondition& cond,
                             std::string& buffer, bool needText) {
    switch (cond.field) {
        case LogEntryField::ID:
        case LogEntryField::LINE_NUMBER: {
            const auto& number = cond.field == LogEntryField::ID ? entry.id : entry.sourceLineNumber;
            if (!number) return nullptr;
            if (needText) buffer = std::to_string(*number);
            return &buffer;
        }
        case LogEntryField::TIMESTAMP:
            if (!entry.timestamp) return nullptr;
            if (needText) buffer = Utils::formatTimestamp(*entry.timestamp);
            return &buffer;
        case LogEntryField::LEVEL:
            if (needText) buffer = Utils::logLevelToString(entry.level);
            return &buffer;
        case LogEntryField::SOURCE_FILE: return &entry.sourceFile;
        case LogEntryField::THREAD_ID: return entry.threadId ? &*entry.threadId : nullptr;
        case LogEntryField::MESSAGE: return &entry.message;
        case LogEntryField::MODULE: return entry.module ? &*entry.module : nullptr;
        case LogEntryField::HOST: return entry.host ? &*entry.host : nullptr;
        case LogEntryField::STRUCTURED_FIELD: return entry.structuredData ? &*entry.structuredData : nullptr;
        case LogEntryField::CUSTOM:
            if (cond.customField) {
                auto it = entry.customFields.find(*cond.customField);
                if (it != entry.customFields.end()) return &it->second;
            }
            return nullptr;
        default: return nullptr;
    }
}

} // namespace

std::optional<std::string> getFieldValue(const LogEntry& entry, const FilterCondition& cond) {
    std::string buffer;
    const auto* text = fieldText(entry, cond, buffer, true);
    if (!text) return std::nullopt;
    if (text == &buffer) return buffer;
    return *text;
}

namespace {

ErrorCode::Result<std::chrono::system_clock::time_point> parseConditionTime(const FilterCondition& cond,
                                                                           const std::string& text) {
    return cond.datetimeFormat ? Utils::parseTimeWithFormats(text, {*cond.datetimeFormat}) : Utils::parseTime(text);
}

ErrorCode::Result<bool> evaluateConditionImpl(const FilterCondition& cond,
                                              const detail::PreparedCondition* prepared,
                                              const LogEntry& entry) {
    std::string buffer;
    if (cond.op == FilterOperator::IS_PRESENT || cond.op == FilterOperator::IS_NOT_NULL) {
        return fieldText(entry, cond, buffer, false) != nullptr;
    }
    if (cond.op == FilterOperator::IS_ABSENT || cond.op == FilterOperator::IS_NULL) {
        return fieldText(entry, cond, buffer, false) == nullptr;
    }

    const auto* timestamp = std::get_if<std::chrono::system_clock::time_point>(&cond.value);
    if (prepared && prepared->datetime && *prepared->datetime) timestamp = &**prepared->datetime;
    if (timestamp && cond.field == LogEntryField::TIMESTAMP) {
        if (!entry.timestamp) return false;
        return compareOrder(*entry.timestamp <=> *timestamp, cond.op);
    }

    // If field is absent, all other operators evaluate to false.
    const auto* text = fieldText(entry, cond, buffer, true);
    if (!text) return false;
    const std::string& fieldValue = *text;
    // With automatic typing, blanks around a value count only when it is compared as text: the kernel writes [   67.128477].
    const auto typedValue = [&] { return cond.valueType == FilterValueType::AUTO ? Utils::trim(fieldValue) : fieldValue; };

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
                found = cond.caseSensitive
                    ? std::ranges::binary_search(set.values, fieldValue)
                    : std::ranges::binary_search(set.values, fieldValue, LogAnalyzerInternal::CaseInsensitiveLess{});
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

    const auto invalidField = [&] {
        return std::unexpected(ErrorCode::Error(Code::ConversionError,
            "Field value is not a valid " + toString(cond.valueType) + ": " + Utils::formatErrorPreview(fieldValue)));
    };

    const auto parseNumber = cond.valueType == FilterValueType::INT
        ? detail::parseFilterInteger : detail::parseFilterNumber;
    const auto compareNumber = [&](const detail::FilterNumber& number, std::string_view constant = {}) -> ErrorCode::Result<bool> {
        const auto value = typedValue();
        const auto field = parseNumber(value);
        if (!field) {
            if (cond.valueType != FilterValueType::AUTO) return invalidField();
            // The field can hold a version, as in release >= 1.9 for v1.10.0.
            if (const auto version = parseVersion(value, cond.op, false)) {
                if (const auto bound = parseVersion(std::string(constant), cond.op, true)) return compareValues(*version, *bound, cond.op);
            }
            return cond.op == FilterOperator::NOT_EQUALS;
        }
        const auto order = detail::compareNumbers(*field, number, value, constant);
        if (order == std::partial_ordering::unordered) return false;
        return compareOrder(order, cond.op);
    };

    const auto compareBool = [&](bool value) -> ErrorCode::Result<bool> {
        const bool automatic = cond.valueType == FilterValueType::AUTO;
        const auto field = detail::parseFilterBool(typedValue(), !automatic);
        if (!field && !automatic) return invalidField();
        if (cond.op == FilterOperator::EQUALS) return field == value;
        if (cond.op == FilterOperator::NOT_EQUALS) return field != value;
        if (automatic && (!field || detail::isRelationalOperator(cond.op))) return false;
        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Invalid operator for BOOL type."));
    };

    return std::visit([&](auto&& condValue) -> ErrorCode::Result<bool> {
        using T = std::decay_t<decltype(condValue)>;

        if constexpr (std::is_same_v<T, int64_t>) {
            return compareNumber(condValue, std::to_string(condValue));
        }
        else if constexpr (std::is_same_v<T, double>) {
            return compareNumber(detail::filterNumberFromFloat(condValue));
        }
        else if constexpr (std::is_same_v<T, bool>) {
            return compareBool(condValue);
        }
        // These types still require parsing the field value at evaluation time, but the condition value is a string.
        else if constexpr (std::is_same_v<T, std::string>) {
             switch (cond.comparisonType()) {
                case FilterValueType::STRING:
                    return compareText(cond, prepared, fieldValue, condValue);

                case FilterValueType::INT:
                case FilterValueType::DOUBLE: {
                    const auto condNum = prepared ? prepared->number : parseNumber(condValue);
                    if (!condNum) {
                        return std::unexpected(ErrorCode::Error(Code::ConversionError,
                            "Condition value is not a valid " + toString(cond.valueType) + ": " + condValue));
                    }
                    return compareNumber(*condNum, condValue);
                }

                case FilterValueType::BOOL: {
                    const auto condBool = prepared ? prepared->boolean : detail::parseFilterBool(condValue, true);
                    if (!condBool) {
                        return std::unexpected(ErrorCode::Error(Code::ConversionError, "Condition value is not a valid BOOL: " + condValue));
                    }
                    return compareBool(*condBool);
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
                    if (!fieldIp) return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Field value is not a valid IP address: " + Utils::formatErrorPreview(fieldValue)));
                    const auto condIp = prepared ? prepared->ipAddress : Utils::parseIpAddress(condValue);
                    if (!condIp) return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Condition value is not a valid IP address: " + condValue));
                    return compareValues(*fieldIp, *condIp, cond.op);
                }

                case FilterValueType::VERSION: {
                    auto fieldVer = Utils::parseSemanticVersion(fieldValue);
                    if (!fieldVer) {
                        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Field value is not a valid Semantic Version: " + Utils::formatErrorPreview(fieldValue)));
                    }
                    const auto condVer = prepared ? prepared->version : Utils::parseSemanticVersion(condValue);
                    if (!condVer) {
                        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Condition value is not a valid Semantic Version: " + condValue));
                    }
                    return compareValues(*fieldVer, *condVer, cond.op);
                }
                
                case FilterValueType::LOG_LEVEL: {
                    auto fieldLevel = entry.level;
                    if (cond.field != LogEntryField::LEVEL) {
                        const auto parsed = detail::parseFilterLevel(fieldValue);
                        if (!parsed) return invalidField();
                        fieldLevel = *parsed;
                    }
                    const auto condLevel = (prepared && prepared->logLevel)
                        ? *prepared->logLevel
                        : detail::parseFilterLevel(condValue);
                    if (!condLevel) return std::unexpected(condLevel.error());
                    if (cond.op == FilterOperator::EQUALS_I) return fieldLevel == *condLevel;
                    if (cond.op == FilterOperator::NOT_EQUALS_I) return fieldLevel != *condLevel;
                    return compareOrder(detail::compareLogLevel(fieldLevel, *condLevel), cond.op);
                }

                case FilterValueType::REGEX: {
                    if (auto valid = detail::validateOperator(FilterValueType::REGEX, cond.op); !valid) return std::unexpected(valid.error());
                    auto matched = matchRegex(cond, prepared, fieldValue, condValue);
                    if (!matched) return matched;
                    const bool negative = cond.op == FilterOperator::NOT_EQUALS || cond.op == FilterOperator::NOT_EQUALS_I ||
                                          cond.op == FilterOperator::NOT_CONTAINS || cond.op == FilterOperator::NOT_CONTAINS_I;
                    return negative ? !*matched : *matched;
                }

                case FilterValueType::AUTO: {
                    if (!detail::isRelationalOperator(cond.op)) return compareText(cond, prepared, fieldValue, condValue);

                    std::optional<detail::PreparedAutoValue> localAuto;
                    const auto& [bound, value] = prepared && prepared->autoValue
                        ? *prepared->autoValue : localAuto.emplace(classifyAutoConstant(condValue, cond.op));

                    if (const auto* version = std::get_if<Utils::SemanticVersion>(&value)) {
                        const bool tagged = isTag(bound);
                        if (const auto field = parseVersion(typedValue(), cond.op, tagged)) return compareValues(*field, *version, cond.op);
                        if (!tagged) return cond.op == FilterOperator::NOT_EQUALS;
                    }
                    if (const auto* address = std::get_if<Utils::IpAddress>(&value)) {
                        auto field = Utils::parseIpAddress(typedValue());
                        return field ? compareValues(*field, *address, cond.op) : cond.op == FilterOperator::NOT_EQUALS;
                    }
                    if (const auto* number = std::get_if<detail::FilterNumber>(&value)) {
                        return compareNumber(*number, bound);
                    }
                    if (const auto* boolean = std::get_if<bool>(&value)) {
                        return compareBool(*boolean);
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
        if (cond.caseSensitive) std::ranges::sort(values);
        else std::ranges::sort(values, LogAnalyzerInternal::CaseInsensitiveLess{});
        set.values = std::move(values);
        prepared->inSet = std::move(set);
        return prepared;
    }

    const auto* condValue = std::get_if<std::string>(&cond.value);
    if (!condValue) {
        return prepared;
    }

    if (!cond.isCompiled(*condValue) && (cond.op == FilterOperator::REGEX || cond.valueType == FilterValueType::REGEX)) {
        try {
            prepared->regex = Utils::compileRegex(*condValue, cond.regexFlags());
        } catch (const std::regex_error& e) {
            prepared->regex = std::unexpected(ErrorCode::Error(Code::InvalidRegex, std::string("Invalid regex in condition: ") + e.what()));
        }
    }

    switch (cond.comparisonType()) {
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
                prepared->autoValue = classifyAutoConstant(*condValue, cond.op);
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
