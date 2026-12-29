// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef FILTER_CONDITION_EVALUATION_H
#define FILTER_CONDITION_EVALUATION_H

#include "filter/condition.h"
#include "core/log/types.h"
#include "core/error.h"
#include <compare>
#include <optional>
#include <string>

namespace filter {

namespace detail {
// With the texts of both numbers, integers beyond 64 bits compare exactly too.
std::partial_ordering compareNumbers(const FilterNumber& field, const FilterNumber& value,
                                     std::string_view fieldText = {}, std::string_view valueText = {});
} // namespace detail

// Internal helper to evaluate a single condition
// Exposed for splitting the implementation from src/filter/expression.cpp
ErrorCode::Result<bool> evaluateCondition(const FilterCondition& cond, const LogEntry& entry);

// Helper to get value from a log entry based on condition field
std::optional<std::string> getFieldValue(const LogEntry& entry, const FilterCondition& cond);

} // namespace filter

#endif // FILTER_CONDITION_EVALUATION_H
