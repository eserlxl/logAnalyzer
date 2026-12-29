// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "filter/i_filter.h"
#include "filter/condition.h"
#include "core/log/types.h"
#include "core/error.h"
#include <chrono>
#include <memory>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace filter {

class LevelFilter : public IFilter {
public:
    explicit LevelFilter(LogLevel level) : targetLevel_(level) {}
    bool matches(const LogEntry &entry) const override {
        return entry.level == targetLevel_;
    }
private:
    LogLevel targetLevel_;
};

class MinLevelFilter : public IFilter {
public:
    explicit MinLevelFilter(LogLevel level) : minLevel_(level) {}
    bool matches(const LogEntry &entry) const override {
        return detail::compareLogLevel(entry.level, minLevel_) >= 0;
    }
private:
    LogLevel minLevel_;
};

class MaxLevelFilter : public IFilter {
public:
    explicit MaxLevelFilter(LogLevel level) : maxLevel_(level) {}
    bool matches(const LogEntry& entry) const override {
        return detail::compareLogLevel(entry.level, maxLevel_) <= 0;
    }
private:
    LogLevel maxLevel_;
};

class KeywordFilter : public IFilter {
public:
    enum class Logic { OR, AND };

    explicit KeywordFilter(std::string keyword, bool isCaseSensitive = false);
    explicit KeywordFilter(std::vector<std::string> keywords,
                           Logic logic = Logic::OR,
                           bool isCaseSensitive = false);
    bool matches(const LogEntry &entry) const override;
private:
    std::vector<std::string> keywords_;
    Logic logic_;
    bool isCaseSensitive_;
};

/// Potential Regular Expression Denial of Service (ReDoS) Vulnerability:
///       If pattern is derived from untrusted user input, a malicious or poorly
///       constructed regex could lead to excessive CPU consumption and application
///       unresponsiveness. Consider rigorous sanitization of user-provided patterns,
///       implementing timeouts (if the regex engine supports it), or using a
///       ReDoS-resistant regex library.
///
class RegexFilter : public IFilter {
public:
    static ErrorCode::Result<std::shared_ptr<RegexFilter>> create(std::string pattern, bool caseSensitive = false);
    bool matches(const LogEntry &entry) const override;

private:
    explicit RegexFilter(std::string pattern, bool caseSensitive);
    std::regex pattern_;
};

class TimeRangeFilter : public IFilter {
public:
    TimeRangeFilter(std::chrono::system_clock::time_point start,
                    std::chrono::system_clock::time_point end);

    bool matches(const LogEntry &entry) const override;
private:
    std::chrono::system_clock::time_point startTime_;
    std::chrono::system_clock::time_point endTime_;
};

class ExclusionFilter : public IFilter {
public:
    explicit ExclusionFilter(std::shared_ptr<IFilter> filter) : filter_(std::move(filter)) {}
    bool matches(const LogEntry &entry) const override {
        return !filter_ || !filter_->matches(entry);
    }
private:
    std::shared_ptr<IFilter> filter_;
};

class CompositeFilter : public IFilter {
public:
    enum class Logic { AND, OR };
    explicit CompositeFilter(Logic logic = Logic::AND) : logic_(logic) {}
    void add(std::shared_ptr<IFilter>&& filter) {
        if (filter) filters_.push_back(std::move(filter));
    }
    bool matches(const LogEntry &entry) const override;
private:
    Logic logic_;
    std::vector<std::shared_ptr<IFilter>> filters_;
};

} // namespace filter
