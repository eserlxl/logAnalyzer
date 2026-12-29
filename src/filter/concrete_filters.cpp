// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "filter/concrete_filters.h"
#include "utils/string.h"
#include "utils/core.h"
#include <algorithm>
#include <regex>
#include <utility>

namespace filter {

KeywordFilter::KeywordFilter(std::string keyword, bool isCaseSensitive)
    : keywords_({std::move(keyword)}), logic_(Logic::OR), isCaseSensitive_(isCaseSensitive) {}

KeywordFilter::KeywordFilter(std::vector<std::string> keywords, Logic logic, bool isCaseSensitive)
    : keywords_(std::move(keywords)), logic_(logic), isCaseSensitive_(isCaseSensitive) {}

bool KeywordFilter::matches(const LogEntry &entry) const {
    if (keywords_.empty()) {
        // If no keywords, AND logic means true (vacuously true), OR logic means false
        return logic_ == Logic::AND;
    }
    
    auto search_fn = [this](const std::string& text, const std::string& keyword) {
        if (isCaseSensitive_) {
            return text.find(keyword) != std::string::npos;
        }
        else {
            return Utils::caseInsensitiveSearch(text, keyword);
        }
    };

    if (logic_ == Logic::OR) {
        return std::any_of(keywords_.begin(), keywords_.end(), [&](const auto& kw) {
            return search_fn(entry.message, kw);
        });
    }
    else { // Logic::AND
        return std::all_of(keywords_.begin(), keywords_.end(), [&](const auto& kw) {
            return search_fn(entry.message, kw);
        });
    }
}

ErrorCode::Result<std::shared_ptr<RegexFilter>> RegexFilter::create(std::string pattern, bool caseSensitive) {
    try {
        return std::shared_ptr<RegexFilter>(new RegexFilter(pattern, caseSensitive));
    } catch (const std::regex_error& e) {
        return std::unexpected(ErrorCode::Error(Code::InvalidRegex, "Invalid regex pattern '" + pattern + "': " + e.what()));
    }
}

RegexFilter::RegexFilter(std::string pattern, bool caseSensitive)
    : pattern_(Utils::compileRegex(pattern, caseSensitive ? std::regex::ECMAScript : std::regex::ECMAScript | std::regex::icase)) {}
bool RegexFilter::matches(const LogEntry &entry) const {
    return std::regex_search(entry.message, pattern_);
}

TimeRangeFilter::TimeRangeFilter(std::chrono::system_clock::time_point start, std::chrono::system_clock::time_point end)
    : startTime_(start), endTime_(end) {}

bool TimeRangeFilter::matches(const LogEntry &entry) const {
    // Only match if the entry has a valid timestamp
    return entry.timestamp.has_value() &&
           entry.timestamp.value() >= startTime_ &&
           entry.timestamp.value() < endTime_;
}

bool CompositeFilter::matches(const LogEntry &entry) const {
    if (filters_.empty()) {
        return logic_ == Logic::AND;
    }

    if (logic_ == Logic::AND) {
        return std::all_of(filters_.begin(), filters_.end(), [&](const auto& filter) {
            return filter->matches(entry);
        });
    } else { // OR
        return std::any_of(filters_.begin(), filters_.end(), [&](const auto& filter) {
            return filter->matches(entry);
        });
    }
}

} // namespace filter
