// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "filter/types.h"
#include <algorithm>
#include <initializer_list>
#include <optional>
#include <string_view>

namespace filter::detail {

struct OperatorName {
    FilterOperator op;
    std::string_view canonical;
    std::initializer_list<std::string_view> aliases{};
    std::initializer_list<std::string_view> queryOnly{};
};

// Keep the spelling used for serialization separate from accepted alternatives.
inline constexpr OperatorName operatorNames[] = {
    {FilterOperator::EQUALS, "EQUALS", {}, {"=", "==", "EQ"}},
    {FilterOperator::NOT_EQUALS, "NOT_EQUALS", {}, {"!=", "NE"}},
    {FilterOperator::LESS_THAN, "LESS_THAN", {}, {"<", "LT"}},
    {FilterOperator::GREATER_THAN, "GREATER_THAN", {}, {">", "GT"}},
    {FilterOperator::LESS_THAN_OR_EQUAL, "LESS_THAN_OR_EQUAL", {"LTE", "LESS_THAN_OR_EQUALS"}, {"<="}},
    {FilterOperator::GREATER_THAN_OR_EQUAL, "GREATER_THAN_OR_EQUAL", {"GTE", "GREATER_THAN_OR_EQUALS"}, {">="}},
    {FilterOperator::CONTAINS, "CONTAINS", {}, {"CT"}},
    {FilterOperator::NOT_CONTAINS, "NOT_CONTAINS", {}, {"NCT"}},
    {FilterOperator::STARTS_WITH, "STARTS_WITH", {}, {"SW"}},
    {FilterOperator::ENDS_WITH, "ENDS_WITH", {}, {"EW"}},
    {FilterOperator::REGEX, "REGEX", {"REGEX_MATCH"}, {"RX", "REGEX_I"}},
    {FilterOperator::EQUALS_I, "EQUALS_I"},
    {FilterOperator::NOT_EQUALS_I, "NOT_EQUALS_I"},
    {FilterOperator::CONTAINS_I, "CONTAINS_I", {}, {"CTI"}},
    {FilterOperator::NOT_CONTAINS_I, "NOT_CONTAINS_I", {}, {"NCTI"}},
    {FilterOperator::STARTS_WITH_I, "STARTS_WITH_I", {}, {"SWI"}},
    {FilterOperator::ENDS_WITH_I, "ENDS_WITH_I", {}, {"EWI"}},
    {FilterOperator::IN, "IN"},
    {FilterOperator::NOT_IN, "NOT_IN"},
    {FilterOperator::IS_PRESENT, "IS_PRESENT", {}, {"PRESENT", "EXISTS"}},
    {FilterOperator::IS_ABSENT, "IS_ABSENT", {}, {"ABSENT", "MISSING"}},
    {FilterOperator::IS_NULL, "IS_NULL", {}, {"NULL"}},
    {FilterOperator::IS_NOT_NULL, "IS_NOT_NULL", {}, {"NOT_NULL", "NON_NULL"}},
};

enum class OperatorSyntax { Json, Query };

// The two readers already normalize case. Only queries allow symbols and short forms such as CT.
inline std::optional<FilterOperator> lookupOperator(std::string_view word, OperatorSyntax syntax) {
    for (const auto& entry : operatorNames) {
        if (word == entry.canonical || std::ranges::contains(entry.aliases, word) ||
            (syntax == OperatorSyntax::Query && std::ranges::contains(entry.queryOnly, word))) {
            return entry.op;
        }
    }
    return std::nullopt;
}

} // namespace filter::detail
