// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "config/cli_helpers.h"
#include "config/cli.h"
#include "config/utils.h"
#include <regex>
#include <sstream>

namespace CLIConfigHelpers {

void trimInPlace(std::string& s) {
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string::npos) {
        s.clear();
        return;
    }
    const auto last = s.find_last_not_of(" \t");
    s = s.substr(first, last - first + 1);
}

std::optional<StatisticConfig> parseStatisticConfig(const std::string& statStr) {
    StatisticConfig config;
    std::string normalized = statStr;
    trimInPlace(normalized);
    const std::string normalizedLower = Utils::toLower(normalized);
    
    struct Shorthand {
        std::string_view prefix;
        StatisticType type;
        const char* param;
        bool isNumber;
    };
    static constexpr Shorthand shorthands[] = {
        {"top_messages:", StatisticType::TOP_MESSAGES, "top_n", true},
        {"percentile_stats:", StatisticType::PERCENTILE_STATS, "field", false},
        {"moving_average_rate:", StatisticType::MOVING_AVERAGE_RATE, "bucket", true},
        {"find_gaps:", StatisticType::FIND_GAPS, "threshold_ms", true},
        {"time_bucket_histogram:", StatisticType::TIME_BUCKET_HISTOGRAM, "bucket", true},
    };
    for (const auto& [prefix, type, param, isNumber] : shorthands) {
        if (!normalizedLower.starts_with(prefix)) continue;
        std::string value = normalized.substr(prefix.size());
        trimInPlace(value);
        if (value.empty() || (isNumber && value.find_first_not_of("0123456789") != std::string::npos)) return std::nullopt;
        config.type = type;
        config.params[param] = value;
        return config;
    }

    auto legacyType = Utils::stringToStatisticType(normalized);
    if (legacyType) {
        config.type = *legacyType;
        return config;
    }

    bool typeFound = false;
    std::string token;
    std::istringstream tokenStream(normalized);
    
    while (std::getline(tokenStream, token, ',')) {
        trimInPlace(token);
        if (token.empty()) continue;
        auto pos = token.find('=');
        if (pos != std::string::npos) {
            std::string key = token.substr(0, pos);
            std::string value = token.substr(pos + 1);
            trimInPlace(key);
            trimInPlace(value);
            if (key.empty()) return std::nullopt;
            const std::string normalizedKey = Utils::toLower(key);
            
            if (normalizedKey == "type") {
                if (typeFound) return std::nullopt;
                auto type = Utils::stringToStatisticType(value);
                if (type) {
                    config.type = *type;
                    typeFound = true;
                } else return std::nullopt; 
            } else {
                config.params[normalizedKey] = value;
            }
        } else {
            auto type = Utils::stringToStatisticType(token);
            if (type) {
                if (typeFound) return std::nullopt;
                config.type = *type;
                typeFound = true;
            } else return std::nullopt;
        }
    }
    return typeFound ? std::optional<StatisticConfig>(config) : std::nullopt;
}

std::pair<std::string, std::string> parseFieldAlias(const std::string& fieldStr) {
    // A field can itself be named "as", so the keyword needs a name in front of it.
    static const std::regex aliasPattern(R"(\s+[aA][sS](\s+|$))");
    static const std::regex missingField(R"(^[aA][sS]\s)");
    std::string field = fieldStr;
    trimInPlace(field);
    std::smatch match;
    if (std::regex_search(field, match, aliasPattern)) {
        std::string alias = match.suffix().str();
        if (alias.empty()) return {"", ""};
        return {match.prefix().str(), std::move(alias)};
    }
    if (std::regex_search(field, missingField)) return {"", ""};
    return {std::move(field), ""};
}

} // namespace CLIConfigHelpers
