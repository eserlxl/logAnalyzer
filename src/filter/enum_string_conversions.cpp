// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "filter/enum_string_conversions.h"
#include "operator_names.h"
#include <algorithm> // For std::transform
#include <cctype>

namespace { // Anonymous namespace for helper function
    std::string toUpper(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c){ return std::toupper(c); });
        return s;
    }
}

namespace filter {

std::string toString(FilterOperator op) {
    for (const auto& entry : detail::operatorNames) {
        if (entry.op == op) return std::string(entry.canonical);
    }
    return "UNKNOWN_OPERATOR";
}

std::optional<FilterOperator> fromStringToFilterOperator(const std::string& opStr) {
    return detail::lookupOperator(toUpper(opStr), detail::OperatorSyntax::Json);
}

// FilterLogicalOperator conversions
std::string toString(FilterLogicalOperator op) {
    switch (op) {
        case FilterLogicalOperator::AND: return "AND";
        case FilterLogicalOperator::OR: return "OR";
        default: return "UNKNOWN_LOGICAL_OPERATOR";
    }
}

std::optional<FilterLogicalOperator> fromStringToFilterLogicalOperator(const std::string& opStr) {
    std::string upperOpStr = toUpper(opStr);
    if (upperOpStr == "AND") return FilterLogicalOperator::AND;
    if (upperOpStr == "OR") return FilterLogicalOperator::OR;
    return std::nullopt;
}

// FilterValueType conversions
std::string toString(FilterValueType type) {
    switch (type) {
        case FilterValueType::UNKNOWN: return "UNKNOWN";
        case FilterValueType::AUTO: return "AUTO";
        case FilterValueType::STRING: return "STRING";
        case FilterValueType::INT: return "INT";
        case FilterValueType::DOUBLE: return "DOUBLE";
        case FilterValueType::BOOL: return "BOOL";
        case FilterValueType::DATETIME: return "DATETIME";
        case FilterValueType::VERSION: return "VERSION";
        case FilterValueType::IP_ADDRESS: return "IP_ADDRESS";
        case FilterValueType::REGEX: return "REGEX";
        case FilterValueType::LOG_LEVEL: return "LOG_LEVEL";
        default: return "UNKNOWN_VALUE_TYPE";
    }
}


std::optional<FilterValueType> fromStringToFilterValueType(const std::string& typeStr) {
    std::string upperTypeStr = toUpper(typeStr);
    if (upperTypeStr == "UNKNOWN" || upperTypeStr == "UNKNOWN_VALUE_TYPE") return FilterValueType::UNKNOWN;
    if (upperTypeStr == "AUTO") return FilterValueType::AUTO;
    if (upperTypeStr == "STRING") return FilterValueType::STRING;
    if (upperTypeStr == "INT") return FilterValueType::INT;
    if (upperTypeStr == "DOUBLE" || upperTypeStr == "FLOAT") return FilterValueType::DOUBLE;
    if (upperTypeStr == "BOOL") return FilterValueType::BOOL;
    if (upperTypeStr == "DATETIME") return FilterValueType::DATETIME;
    if (upperTypeStr == "VERSION") return FilterValueType::VERSION;
    if (upperTypeStr == "IP_ADDRESS") return FilterValueType::IP_ADDRESS;
    if (upperTypeStr == "REGEX") return FilterValueType::REGEX;
    if (upperTypeStr == "LOG_LEVEL") return FilterValueType::LOG_LEVEL;
    return std::nullopt;
}

// NOTE: SortBy / SortOrder string conversions intentionally live only in
// Utils:: (src/utils/core.cpp) — see Utils::sortByToString / stringToSortBy /
// sortOrderToString / stringToSortOrder. The filter:: duplicates were unused
// and were removed to keep a single source of truth.

} // namespace filter
