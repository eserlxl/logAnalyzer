// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "filter/expression.h"
#include "filter/legacy.h"
#include "filter/condition_evaluation.h"
#include "filter/enum_string_conversions.h"
#include "utils/core.h"
#include "utils/time.h"
#include "utils/string.h"
#include "utils/version.h"
#include "utils/ip_address.h"
#include <regex>
#include <chrono>
#include <limits>
#include <cmath>
#include <stdexcept>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sstream>

namespace filter {

namespace { // Unnamed namespace for internal helper functions

std::string join(const std::vector<std::string>& elements, const std::string& delimiter) {
    if (elements.empty()) {
        return "";
    }
    size_t totalSize = 0;
    for (const auto& s : elements) totalSize += s.size();
    totalSize += delimiter.size() * (elements.size() - 1);
    
    std::string result;
    result.reserve(totalSize);
    result += elements[0];
    for (size_t i = 1; i < elements.size(); ++i) {
        result += delimiter;
        result += elements[i];
    }
    return result;
}

} // Unnamed namespace

ErrorCode::Result<FilterCondition> createFilterRuleCondition(const FilterRule& rule) {
    if (rule.field == LogEntryField::UNKNOWN) {
        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "FilterRule has an unrecognized field."));
    }
    if (detail::isLevelComparison(rule.field, rule.op)) {
        return FilterCondition::createTyped(rule.field, rule.op, rule.value, FilterValueType::LOG_LEVEL, rule.caseSensitive);
    }
    if (!detail::isRelationalOperator(rule.op)) {
        auto condition = FilterCondition::createString(rule.field, rule.op, rule.value, rule.caseSensitive);
        // The string factory defers regex errors, but configured rules must fail at startup.
        if (condition && rule.op == FilterOperator::REGEX && !FilterCondition(*condition).compileRegex()) {
            return std::unexpected(ErrorCode::Error(Code::InvalidRegex, "Invalid regex pattern in FilterRule: " + rule.value));
        }
        return condition;
    }
    switch (rule.field) {
        case LogEntryField::ID:
        case LogEntryField::LINE_NUMBER:
            if (!detail::parseFilterInteger(rule.value)) {
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "FilterRule operator for field '" +
                    Utils::logEntryFieldToString(rule.field) + "' requires a numeric value, but got '" + rule.value + "'."));
            }
            return FilterCondition::createTyped(rule.field, rule.op, rule.value, FilterValueType::INT, rule.caseSensitive);
        case LogEntryField::TIMESTAMP: {
            auto timestamp = Utils::parseTime(rule.value);
            if (!timestamp) return std::unexpected(timestamp.error());
            return FilterCondition(rule.field, rule.op, *timestamp, FilterValueType::DATETIME, false, detail::timestampFormat);
        }
        default:
            return FilterCondition::createTyped(rule.field, rule.op, rule.value, FilterValueType::AUTO, rule.caseSensitive);
    }
}

FilterExpression::FilterExpression(FilterCondition condition, bool negated)
    : type_(ExpressionType::CONDITION),
      condition_(std::move(condition)),
      prepared_(detail::prepareCondition(*condition_)),
      negated_(negated) {}

ErrorCode::Result<bool> FilterExpression::evaluate(const LogEntry& entry) const {
    ErrorCode::Result<bool> result = false;
    switch (type_) {
        case ExpressionType::EMPTY:
            result = true;
            break;
        case ExpressionType::CONDITION:
            result = prepared_ ? detail::evaluatePreparedCondition(*condition_, *prepared_, entry)
                               : evaluateCondition(*condition_, entry);
            break;
        case ExpressionType::LOGICAL: {
            // One false operand decides AND and one true operand decides OR, even next to an error.
            const bool deciding = *logicalOperator_ == FilterLogicalOperator::OR;
            result = !deciding;
            for (const auto& expr : expressions_) {
                auto subResult = expr.evaluate(entry);
                if (!subResult) {
                    if (result.has_value()) result = std::move(subResult);
                } else if (*subResult == deciding) {
                    result = deciding;
                    break;
                }
            }
            break;
        }
    }

    if (negated_) {
        if (!result) return result;
        return !*result;
    }
    return result;
}

ErrorCode::Result<void> FilterExpression::validate() const {
    switch (type_) {
        case ExpressionType::EMPTY: return {};
        case ExpressionType::CONDITION: {
            if (condition_) {
                auto res = condition_->validate();
                if (!res) return res;
                
                const bool isRegex = condition_->op == FilterOperator::REGEX ||
                    (condition_->valueType == FilterValueType::REGEX &&
                     condition_->op != FilterOperator::IS_PRESENT && condition_->op != FilterOperator::IS_ABSENT &&
                     condition_->op != FilterOperator::IS_NULL && condition_->op != FilterOperator::IS_NOT_NULL &&
                     condition_->op != FilterOperator::IN && condition_->op != FilterOperator::NOT_IN);
                if (isRegex) {
                    if (!std::holds_alternative<std::string>(condition_->value)) {
                        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Value for REGEX operator must be a string."));
                    }
                    try {
                        std::regex(std::get<std::string>(condition_->value), condition_->regexFlags());
                    } catch (const std::regex_error& e) {
                        return std::unexpected(ErrorCode::Error(Code::InvalidRegex, std::string("Invalid regex pattern: ") + e.what()));
                    }
                }
            }
            return {};
        }
        case ExpressionType::LOGICAL:
            if (expressions_.empty()) {
                return std::unexpected(ErrorCode::Error(Code::ValidationError, "Filter expression is invalid: logical expression must have at least one operand."));
            }
            for (const auto& expr : expressions_) {
                auto result = expr.validate();
                if (!result) return result;
            }
            return {};
    }
    return {};
}

FilterExpression FilterExpression::simplify() const {
    if (isLogical()) {
        std::vector<FilterExpression> newExpressions;
        newExpressions.reserve(expressions_.size());
for (const auto& child : expressions_) {
            newExpressions.push_back(child.simplify());
        }
        // Basic simplification: flatten nested AND/OR of the same type
        std::vector<FilterExpression> flattenedExpressions;
        for (auto&& expr : newExpressions) {
            if (expr.isLogical() && expr.getLogicalOperator() == logicalOperator_ && !expr.isNegated()) {
                for (auto&& subExpr : expr.expressions_) {
                    flattenedExpressions.push_back(std::move(subExpr));
                }
            } else {
                flattenedExpressions.push_back(std::move(expr));
            }
        }
        return {*logicalOperator_, std::move(flattenedExpressions), negated_};
    }
    return *this;
}

void FilterExpression::visit(const std::function<void(const FilterCondition&)>& visitor) const {
    if (isCondition() && condition_) {
        visitor(*condition_);
    } else if (isLogical()) {
        for (const auto& child : expressions_) {
            child.visit(visitor);
        }
    }
}

std::string FilterExpression::toString() const {
    std::string coreStr;
    switch (type_) {
        case ExpressionType::EMPTY:
            coreStr = "EMPTY";
            break;
        case ExpressionType::CONDITION:
            coreStr = conditionToString(*condition_);
            break;
        case ExpressionType::LOGICAL: {
            if (expressions_.empty()) {
                coreStr = "EMPTY";
            } else {
                std::string opStr = " " + filter::toString(*logicalOperator_) + " ";
                std::vector<std::string> parts;
                parts.reserve(expressions_.size());
for (const auto& expr : expressions_) {
                    parts.push_back(expr.toString());
                }
                coreStr = "(" + join(parts, opStr) + ")";
            }
            break;
        }
        default:
            coreStr = "INVALID";
    }

    if (negated_) {
        return "NOT (" + coreStr + ")";
    }
    return coreStr;
}

FilterExpression FilterExpression::clone() const {
    return *this;
}

std::string FilterExpression::conditionToString(const FilterCondition& cond) {
    std::string fieldStr = cond.customField ? *cond.customField : Utils::logEntryFieldToString(cond.field);
    if (cond.customField && fieldStr.find_first_of(" \t\n\r\f\v()',\"=!<>&|") != std::string::npos) {
        fieldStr = (std::ostringstream() << "custom." << std::quoted(fieldStr)).str();
    } else if (cond.customField &&
        (Utils::stringToLogEntryField(fieldStr) != LogEntryField::UNKNOWN || Utils::caseInsensitiveStarts(fieldStr, "custom.") ||
         Utils::caseInsensitiveEquals(fieldStr, "and") || Utils::caseInsensitiveEquals(fieldStr, "or") ||
         Utils::caseInsensitiveEquals(fieldStr, "not") || Utils::caseInsensitiveEquals(fieldStr, "is"))) {
        fieldStr.insert(0, "custom.");
    }

    std::ostringstream out;
    if (const auto* values = std::get_if<std::vector<std::string>>(&cond.value);
        values && (cond.op == FilterOperator::IN || cond.op == FilterOperator::NOT_IN)) {
        const bool in = cond.op == FilterOperator::IN;
        // Query lists require a member. Even NOT_IN fails for a missing field.
        if (values->empty()) {
            if (!in) return fieldStr + " IS_PRESENT";
            return "(" + fieldStr + " IS_PRESENT AND " + fieldStr + " IS_ABSENT)";
        }
        // Only level lists ignore case in the query language.
        if (!cond.caseSensitive && cond.field != LogEntryField::LEVEL) {
            out << '(';
            for (size_t i = 0; i < values->size(); ++i) {
                if (i > 0) out << (in ? " OR " : " AND ");
                out << fieldStr << (in ? " EQUALS_I " : " NOT_EQUALS_I ") << std::quoted((*values)[i]);
            }
            out << ')';
            return std::move(out).str();
        }
    }
    out << fieldStr << ' ' << filter::toString(cond.op);
    if (cond.op == FilterOperator::IS_PRESENT || cond.op == FilterOperator::IS_ABSENT || cond.op == FilterOperator::IS_NULL || cond.op == FilterOperator::IS_NOT_NULL) {
        return std::move(out).str();
    }

    out << ' ';
    std::visit([&](const auto& arg) {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_same_v<T, std::string>) {
            if (cond.valueType == FilterValueType::AUTO &&
                (cond.op == FilterOperator::EQUALS || cond.op == FilterOperator::NOT_EQUALS) &&
                (detail::parseFilterNumber(arg) || detail::parseFilterBool(arg, false))) {
                out << arg;
            } else {
                out << std::quoted(arg);
            }
        } else if constexpr (std::is_same_v<T, int64_t> || std::is_same_v<T, double>) {
            out << nlohmann::json(arg).dump(); // Exact, with a decimal point in every locale.
        } else if constexpr (std::is_same_v<T, bool>) {
            out << (arg ? "true" : "false");
        } else if constexpr (std::is_same_v<T, std::vector<std::string>>) {
            out << '(';
            for (size_t i = 0; i < arg.size(); ++i) {
                if (i > 0) out << ", ";
                out << std::quoted(arg[i]);
            }
            out << ')';
        } else if constexpr (std::is_same_v<T, std::chrono::system_clock::time_point>) {
            out << std::quoted(Utils::format_iso8601(arg));
        } else if constexpr (std::is_same_v<T, std::monostate>) {
            out << "NULL";
        }
    }, cond.value);

    return std::move(out).str();
}

// --- Other FilterExpression methods ---
FilterExpression FilterExpression::makeEmpty(bool negated) {
    FilterExpression e;
    e.negated_ = negated;
    return e;
}
FilterExpression FilterExpression::makeCondition(FilterCondition condition, bool negated) {
    return FilterExpression(std::move(condition), negated);
}
FilterExpression FilterExpression::makeAnd(std::vector<FilterExpression> expressions, bool negated) {
    return FilterExpression(FilterLogicalOperator::AND, std::move(expressions), negated).simplify();
}
FilterExpression FilterExpression::makeOr(std::vector<FilterExpression> expressions, bool negated) {
    return FilterExpression(FilterLogicalOperator::OR, std::move(expressions), negated).simplify();
}
FilterExpression FilterExpression::makeNot(FilterExpression expr) {
    expr.negated_ = !expr.negated_;
    return expr;
}

} // namespace filter
