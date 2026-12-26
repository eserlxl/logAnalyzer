// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "stats/core.h"
#include <memory>
#include <utility>
#include <vector>
#include <map>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

void LogAnalyzer::addStatisticCollector(std::shared_ptr<IStatisticCollector> collector) {
    if (collector) {
        std::unique_lock lock(stateMutex_);
        collectors_.push_back(std::move(collector));
    }
}

void LogAnalyzer::processEntryForStatistics(const LogEntry& entry) {
    std::unique_lock lock(stateMutex_);
    processEntryForStatistics_NoLock(entry);
}

void LogAnalyzer::processEntryForStatistics_NoLock(const LogEntry& entry) {
    for (const auto& collector : collectors_) {
        collector->collect(entry);
    }
}

void LogAnalyzer::removeStatisticCollector(const std::shared_ptr<IStatisticCollector>& collector) {
    if (!collector) {
        return;
    }
    std::unique_lock lock(stateMutex_);
    std::erase(collectors_, collector);
}

void LogAnalyzer::clearStatisticCollectors() {
    std::unique_lock lock(stateMutex_);
    collectors_.clear();
}

void LogAnalyzer::resetStatisticCollectors() {
    std::unique_lock lock(stateMutex_);
    resetStatisticCollectors_NoLock();
}

void LogAnalyzer::resetStatisticCollectors_NoLock() {
    for (const auto& collector : collectors_) {
        collector->reset();
    }
}

void LogAnalyzer::processEntriesForStatistics(std::span<const LogEntry> entries) {
    std::unique_lock lock(stateMutex_);
    processEntriesForStatistics_NoLock(entries);
}

void LogAnalyzer::processEntriesForStatistics_NoLock(std::span<const LogEntry> entries) {
    for (const auto& entry : entries) {
        processEntryForStatistics_NoLock(entry);
    }
}

void LogAnalyzer::processEntriesForStatistics(std::generator<const LogEntry&> entries) {
    // Advancing the generator may call back into this analyzer.
    for (const auto& entry : entries) {
        processEntryForStatistics(entry);
    }
}

std::map<std::string, json> LogAnalyzer::getAllStatisticReports() const {
    std::shared_lock lock(stateMutex_);
    std::vector<std::string> names;
    names.reserve(collectors_.size());
    std::map<std::string, size_t> nextSuffix;
    // Reserve each collector's own name before assigning any suffixes.
    for (const auto& collector : collectors_) {
        names.push_back(collector->getName());
        nextSuffix.try_emplace(names.back(), 1);
    }

    std::map<std::string, json> reports;
    for (size_t i = 0; i < collectors_.size(); ++i) {
        const auto& name = names[i];
        auto& suffix = nextSuffix.at(name);
        auto key = name;
        if (suffix == 1) {
            ++suffix;
        } else {
            do {
                key = name + "_" + std::to_string(suffix++);
            } while (nextSuffix.contains(key));
        }
        reports.emplace(std::move(key), collectors_[i]->generateReport());
    }
    return reports;
}

// Factory method for creating statistic collectors
std::shared_ptr<IStatisticCollector> LogAnalyzer::createStatisticCollector(const StatisticConfig& config) {
    return Statistics::createCollector(config);
}
