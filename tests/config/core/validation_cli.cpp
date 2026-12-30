// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "config/cli.h"
#include <iterator>
#include <type_traits>

static_assert(std::is_same_v<decltype(Config::LogLevelMap)::mapped_type, LogLevel>);
static_assert(std::is_same_v<decltype(Config::FilterLogicMap)::mapped_type, filter::FilterLogicalOperator>);
static_assert(std::is_same_v<decltype(Config::SortByMap)::mapped_type, filter::SortBy>);
static_assert(std::is_same_v<decltype(Config::SortOrderMap)::mapped_type, filter::SortOrder>);
static_assert(std::is_same_v<decltype(Config::ColorOptionMap)::mapped_type, Config::ColorOption>);
static_assert(std::is_same_v<decltype(Config::ParserErrorActionMap)::mapped_type, ParserErrorAction>);

bool parseStartupOptions() {
    const char* args[] = {"logs", "-", "--level", "ERROR", "--sort-by", "msg", "--order", "desc",
                          "--logic", "OR", "--color", "never", "--on-parse-error", "fail", "--map-level", "bad=ERROR"};
    const auto parsed = CLIConfig::parseCLI(std::size(args), args);
    if (!parsed) return false;
    const auto& [settings, options] = *parsed;
    return options.filterLevels == std::vector{LogLevel::ERROR} && options.sortBy == filter::SortBy::MESSAGE &&
           options.sortOrder == filter::SortOrder::DESCENDING && options.filterLogic == filter::FilterLogicalOperator::OR &&
           options.colorOption == Config::ColorOption::NEVER && options.parserErrorAction == ParserErrorAction::Throw &&
           settings.customLogLevelMappings.at("bad") == LogLevel::ERROR;
}
