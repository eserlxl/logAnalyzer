// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "filter/parser.h"
#include "filter/condition.h"
#include "operator_names.h"
#include "utils/core.h"
#include "utils/string.h"
#include <cctype>
#include <string_view>
#include <vector>

namespace filter {

namespace {

enum class TokenKind {
    Identifier,
    StringLiteral,
    Operator,
    LParen,
    RParen,
    Comma,
    End
};

struct Token {
    TokenKind kind{};
    std::string text;
    size_t pos = 0;
};

class QueryTokenizer {
public:
    explicit QueryTokenizer(std::string_view input) : input_(input) {}

    ErrorCode::Result<std::vector<Token>> tokenize() {
        std::vector<Token> tokens;
        while (pos_ < input_.size()) {
            const char ch = input_[pos_];
            if (std::isspace(static_cast<unsigned char>(ch))) {
                ++pos_;
                continue;
            }

            if (ch == '(') {
                tokens.push_back({TokenKind::LParen, "(", pos_++});
                continue;
            }
            if (ch == ')') {
                tokens.push_back({TokenKind::RParen, ")", pos_++});
                continue;
            }
            if (ch == ',') {
                tokens.push_back({TokenKind::Comma, ",", pos_++});
                continue;
            }

            if (ch == '\'' || ch == '"') {
                auto stringToken = readStringLiteral();
                if (!stringToken) {
                    return std::unexpected(stringToken.error());
                }
                tokens.push_back(std::move(*stringToken));
                continue;
            }

            if (ch == '=' || ch == '!' || ch == '<' || ch == '>' || atLogicalSymbol()) {
                tokens.push_back(readOperator());
                continue;
            }

            auto identifier = readIdentifier();
            if (!identifier) return std::unexpected(identifier.error());
            tokens.push_back(std::move(*identifier));
        }

        tokens.push_back({TokenKind::End, "", pos_});
        return tokens;
    }

private:
    bool atLogicalSymbol() const {
        const auto rest = input_.substr(pos_);
        return rest.starts_with("&&") || rest.starts_with("||");
    }

    ErrorCode::Result<Token> readStringLiteral() {
        const char quote = input_[pos_];
        const size_t start = pos_;
        ++pos_;

        std::string value;
        while (pos_ < input_.size()) {
            const char ch = input_[pos_++];
            if (ch == '\\' && pos_ < input_.size() &&
                (input_[pos_] == '\'' || input_[pos_] == '"' || input_[pos_] == '\\')) {
                value.push_back(input_[pos_++]);
                continue;
            }
            if (ch == quote) {
                return Token{TokenKind::StringLiteral, std::move(value), start};
            }
            value.push_back(ch);
        }

        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Unterminated string literal at position " + std::to_string(start)));
    }

    Token readOperator() {
        const size_t start = pos_;
        const char first = input_[pos_++];
        if (pos_ < input_.size()) {
            const char second = input_[pos_];
            if ((first == '!' && second == '=') ||
                (first == '<' && second == '=') ||
                (first == '>' && second == '=') ||
                (first == '=' && second == '=') ||
                ((first == '&' || first == '|') && second == first)) {
                ++pos_;
                return Token{TokenKind::Operator, std::string{first, second}, start};
            }
        }
        return Token{TokenKind::Operator, std::string(1, first), start};
    }

    ErrorCode::Result<Token> readIdentifier() {
        const size_t start = pos_;
        std::string value;
        while (pos_ < input_.size()) {
            const char ch = input_[pos_];
            if (std::isspace(static_cast<unsigned char>(ch)) || ch == '(' || ch == ')' || ch == ',' ||
                ch == '\'' || ch == '"' || ch == '=' || ch == '!' || ch == '<' || ch == '>' || atLogicalSymbol()) {
                break;
            }
            value.push_back(ch);
            ++pos_;
        }
        // Quotes hold a name with spaces or signs of the syntax, as in custom."request id".
        if (Utils::caseInsensitiveEquals(value, "custom.") && pos_ < input_.size() && (input_[pos_] == '\'' || input_[pos_] == '"')) {
            auto name = readStringLiteral();
            if (!name) return name;
            value += name->text;
        }
        return Token{TokenKind::Identifier, std::move(value), start};
    }

    std::string_view input_;
    size_t pos_ = 0;
};

class QueryParser {
public:
    explicit QueryParser(const std::vector<Token>& tokens) : tokens_(tokens) {}

    ErrorCode::Result<FilterExpression> parse() {
        auto expr = parseOrExpression(0);
        if (!expr) {
            return std::unexpected(expr.error());
        }
        if (current().kind != TokenKind::End) {
            return syntaxError("Expected AND or OR after a condition. A value with spaces needs quotes.");
        }
        return expr;
    }

private:
    ErrorCode::Result<FilterExpression> parseOrExpression(size_t depth) {
        auto first = parseAndExpression(depth);
        if (!first || !matchOrOperator()) return first;

        std::vector<FilterExpression> operands;
        operands.push_back(std::move(*first));
        do {
            auto next = parseAndExpression(depth);
            if (!next) return std::unexpected(next.error());
            operands.push_back(std::move(*next));
        } while (matchOrOperator());
        return FilterExpression::makeOr(std::move(operands));
    }

    ErrorCode::Result<FilterExpression> parseAndExpression(size_t depth) {
        auto first = parseUnaryExpression(depth);
        if (!first || !matchAndOperator()) return first;

        std::vector<FilterExpression> operands;
        operands.push_back(std::move(*first));
        do {
            auto next = parseUnaryExpression(depth);
            if (!next) return std::unexpected(next.error());
            operands.push_back(std::move(*next));
        } while (matchAndOperator());
        return FilterExpression::makeAnd(std::move(operands));
    }

    ErrorCode::Result<FilterExpression> parseUnaryExpression(size_t depth) {
        if (depth > MAX_JSON_RECURSION_DEPTH) {
            return syntaxError("Maximum query nesting depth exceeded.");
        }
        if (matchNotOperator()) {
            auto expr = parseUnaryExpression(depth + 1);
            if (!expr) return std::unexpected(expr.error());
            return FilterExpression::makeNot(std::move(*expr));
        }
        return parsePrimaryExpression(depth);
    }

    ErrorCode::Result<FilterExpression> parsePrimaryExpression(size_t depth) {
        if (match(TokenKind::LParen)) {
            auto expr = parseOrExpression(depth + 1);
            if (!expr) return std::unexpected(expr.error());
            if (!match(TokenKind::RParen)) {
                return syntaxError("Missing closing parenthesis in query.");
            }
            return expr;
        }
        return parseConditionExpression();
    }

    ErrorCode::Result<FilterExpression> parseConditionExpression() {
        const auto fieldRes = consumeIdentifier(current().kind == TokenKind::StringLiteral
            ? R"(Expected field name in condition. A quoted name needs the prefix, as in custom."request id".)"
            : "Expected field name in condition.");
        if (!fieldRes) return std::unexpected(fieldRes.error());
        const std::string fieldToken = *fieldRes;

        // A condition has a flag for the case, so regex_i is no operator of its own.
        const bool ignoreCase = Utils::caseInsensitiveEquals(current().text, "regex_i");
        auto opRes = parseOperator();
        if (!opRes) return std::unexpected(opRes.error());
        const auto op = *opRes;

        const auto [field, customField] = resolveField(fieldToken);

        if (isUnaryOperator(op)) {
            auto condRes = buildCondition(field, customField, op, "");
            if (!condRes) return std::unexpected(condRes.error());
            return FilterExpression::makeCondition(std::move(*condRes));
        }

        if (op == FilterOperator::IN || op == FilterOperator::NOT_IN) {
            auto setValuesRes = parseSetValues();
            if (!setValuesRes) return std::unexpected(setValuesRes.error());
            auto setCondRes = buildSetCondition(field, customField, op, std::move(*setValuesRes));
            if (!setCondRes) return std::unexpected(setCondRes.error());
            return FilterExpression::makeCondition(std::move(*setCondRes));
        }

        const bool quoted = current().kind == TokenKind::StringLiteral;
        auto valueRes = consumeValue("Expected value in condition.");
        if (!valueRes) return std::unexpected(valueRes.error());

        auto condRes = buildCondition(field, customField, op, std::move(*valueRes), quoted, ignoreCase);
        if (!condRes) return std::unexpected(condRes.error());
        return FilterExpression::makeCondition(std::move(*condRes));
    }

    ErrorCode::Result<std::vector<std::string>> parseSetValues() {
        if (!match(TokenKind::LParen)) {
            return syntaxError("IN/NOT_IN expects values inside parentheses.");
        }

        std::vector<std::string> values;
        while (true) {
            auto valueRes = consumeValue("Expected value in IN/NOT_IN list.");
            if (!valueRes) return std::unexpected(valueRes.error());
            values.push_back(std::move(*valueRes));

            if (match(TokenKind::Comma)) {
                continue;
            }
            break;
        }

        if (!match(TokenKind::RParen)) {
            return syntaxError("Missing closing ')' for IN/NOT_IN list.");
        }

        return values;
    }

    ErrorCode::Result<FilterOperator> parseOperator() {
        const bool symbol = current().kind == TokenKind::Operator;
        if (!symbol && current().kind != TokenKind::Identifier) {
            return syntaxError("Expected operator in condition.");
        }

        const auto opToken = Utils::toUpper(consume().text);
        if (opToken == "NOT") {
            auto nextOpRes = consumeIdentifier("Expected operator after NOT.");
            if (!nextOpRes) return std::unexpected(nextOpRes.error());
            const std::string nextOp = Utils::toUpper(*nextOpRes);
            if (nextOp == "IN") return FilterOperator::NOT_IN;
            if (nextOp == "CONTAINS") return FilterOperator::NOT_CONTAINS;
            if (nextOp == "EQUALS") return FilterOperator::NOT_EQUALS;
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Unsupported NOT operator: " + nextOp));
        }
        if (opToken == "IS") {
            auto nextOpRes = consumeIdentifier("Expected IS operator qualifier.");
            if (!nextOpRes) return std::unexpected(nextOpRes.error());
            const std::string nextOp = Utils::toUpper(*nextOpRes);
            if (nextOp == "NULL") return FilterOperator::IS_NULL;
            if (nextOp == "PRESENT") return FilterOperator::IS_PRESENT;
            if (nextOp == "ABSENT") return FilterOperator::IS_ABSENT;
            if (nextOp == "NOT") {
                auto finalOpRes = consumeIdentifier("Expected token after IS NOT.");
                if (!finalOpRes) return std::unexpected(finalOpRes.error());
                const std::string finalOp = Utils::toUpper(*finalOpRes);
                if (finalOp == "NULL") return FilterOperator::IS_NOT_NULL;
                return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Unsupported IS NOT operator: " + finalOp));
            }
            return std::unexpected(ErrorCode::Error(Code::InvalidArgument, "Unsupported IS operator: " + nextOp));
        }

        if (auto op = detail::lookupOperator(opToken, detail::OperatorSyntax::Query)) return *op;
        const auto prefix = symbol ? "Unsupported operator: " : "Unsupported operator token: ";
        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, prefix + opToken));
    }

    static bool isUnaryOperator(FilterOperator op) {
        return op == FilterOperator::IS_NULL || op == FilterOperator::IS_NOT_NULL ||
               op == FilterOperator::IS_PRESENT || op == FilterOperator::IS_ABSENT;
    }

    static std::pair<LogEntryField, std::optional<std::string>> resolveField(const std::string& token) {
        const std::string upper = Utils::toUpper(token);
        if (upper.rfind("CUSTOM.", 0) == 0 && token.size() > 7) {
            return {LogEntryField::CUSTOM, token.substr(7)};
        }

        const auto field = Utils::stringToLogEntryField(token);
        if (field != LogEntryField::UNKNOWN) {
            return {field, std::nullopt};
        }

        // Treat unknown field names as custom fields.
        return {LogEntryField::CUSTOM, token};
    }

    static ErrorCode::Result<FilterCondition> buildSetCondition(
        LogEntryField field,
        const std::optional<std::string>& customField,
        FilterOperator op,
        std::vector<std::string> values) {
        
        FilterCondition cond(field, op, std::move(values), FilterValueType::STRING,
                             true, std::nullopt, customField);
        if (auto result = cond.validate(); !result) return std::unexpected(result.error());
        return cond;
    }

    static ErrorCode::Result<FilterCondition> buildCondition(
        LogEntryField field,
        const std::optional<std::string>& customField,
        FilterOperator op,
        std::string value,
        bool quoted = false,
        bool ignoreCase = false) {

        FilterCondition cond(field, op, std::monostate{}, FilterValueType::STRING,
                             true, std::nullopt, customField);
        if (isUnaryOperator(op)) return cond;

        cond.caseSensitive = !ignoreCase && !detail::isCaseInsensitiveOperator(op);
        if (field == LogEntryField::TIMESTAMP && detail::isRelationalOperator(op)) {
            auto timestamp = Utils::parseTime(value);
            if (!timestamp) return std::unexpected(timestamp.error());
            cond.valueType = FilterValueType::DATETIME;
            cond.datetimeFormat = detail::timestampFormat;
            cond.value = *timestamp;
        } else {
            if (detail::isLevelComparison(field, op)) {
                cond.valueType = FilterValueType::LOG_LEVEL;
            } else if (detail::isRelationalOperator(op)) {
                const bool literal = quoted && (op == FilterOperator::EQUALS || op == FilterOperator::NOT_EQUALS) &&
                    (detail::parseFilterNumber(value) || detail::parseFilterBool(value, false));
                if (!literal) cond.valueType = FilterValueType::AUTO;
            }
            cond.value = std::move(value);
        }

        if (op == FilterOperator::REGEX) {
            if (auto result = cond.compileRegex(); !result) return std::unexpected(result.error());
        }
        if (auto result = cond.validate(); !result) return std::unexpected(result.error());
        return cond;
    }

    bool match(TokenKind kind) {
        if (current().kind == kind) {
            ++idx_;
            return true;
        }
        return false;
    }

    bool matchLogicalOperator(std::string_view keyword, std::string_view symbol) {
        const auto& token = current();
        if ((token.kind == TokenKind::Identifier && Utils::caseInsensitiveEquals(token.text, keyword)) ||
            (token.kind == TokenKind::Operator && token.text == symbol)) {
            ++idx_;
            return true;
        }
        return false;
    }

    bool matchAndOperator() { return matchLogicalOperator("AND", "&&"); }
    bool matchOrOperator() { return matchLogicalOperator("OR", "||"); }
    bool matchNotOperator() { return matchLogicalOperator("NOT", "!"); }

    ErrorCode::Result<std::string> consumeIdentifier(const std::string& errMsg) {
        if (current().kind != TokenKind::Identifier) {
            return syntaxError(errMsg);
        }
        return consume().text;
    }

    ErrorCode::Result<std::string> consumeValue(const std::string& errMsg) {
        if (current().kind != TokenKind::Identifier && current().kind != TokenKind::StringLiteral) {
            return syntaxError(errMsg);
        }
        return consume().text;
    }

    std::unexpected<ErrorCode::Error> syntaxError(const std::string& message) const {
        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, message + " At position " + std::to_string(current().pos)));
    }

    const Token& current() const {
        return tokens_[idx_];
    }

    const Token& consume() {
        return tokens_[idx_++];
    }

    const std::vector<Token>& tokens_;
    size_t idx_ = 0;
};

} // namespace

ErrorCode::Result<FilterExpression> parseQuery(const std::string& query) {
    QueryTokenizer tokenizer(query);
    auto tokensRes = tokenizer.tokenize();
    if (!tokensRes) {
        return std::unexpected(tokensRes.error());
    }
    QueryParser parser(*tokensRes);
    return parser.parse();
}

} // namespace filter
