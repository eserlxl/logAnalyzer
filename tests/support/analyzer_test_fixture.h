// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "helper.h"
#include "analyzer/core.h"

class AnalyzerTestFixture : public FilterTestFixture {
protected:
    LogAnalyzer analyzer;
    std::vector<LogEntry> baseEntries;

    void SetUp() override {
        nextId = 1;
        baseEntries.clear();
        
        // 8 entries: CRITICAL(1), DEBUG(2), ERROR(2), INFO(2), WARNING(1)
        // Thread IDs: 5 entries with threadId (101-105), 3 without
        baseEntries.push_back(createLogEntry(LogLevel::INFO, "User logged in.", "source1.log", {}, std::nullopt, Utils::parseTime("2023-01-01 10:00:30").value(), std::nullopt, "101"));
        baseEntries.push_back(createLogEntry(LogLevel::WARNING, "Request completed.", "source2.log", {}, std::nullopt, Utils::parseTime("2023-01-01 10:01:00").value(), std::nullopt, "102"));
        baseEntries.push_back(createLogEntry(LogLevel::INFO, "Processing request.", "source1.log", {}, std::nullopt, Utils::parseTime("2023-01-01 10:02:30").value()));
        baseEntries.push_back(createLogEntry(LogLevel::ERROR, "User logged out.", "source1.log", {}, std::nullopt, Utils::parseTime("2023-01-01 10:03:30").value(), std::nullopt, "103"));
        baseEntries.push_back(createLogEntry(LogLevel::ERROR, "Failed to connect to DB.", "source3.log", {}, std::nullopt, Utils::parseTime("2023-01-01 10:04:30").value()));
        baseEntries.push_back(createLogEntry(LogLevel::DEBUG, "Debugging cache.", "source2.log", {}, std::nullopt, Utils::parseTime("2023-01-01 10:05:00").value(), std::nullopt, "104"));
        baseEntries.push_back(createLogEntry(LogLevel::DEBUG, "Debugging memory.", "source1.log", {}, std::nullopt, Utils::parseTime("2023-01-01 10:05:30").value()));
        baseEntries.push_back(createLogEntry(LogLevel::CRITICAL, "Disk full.", "source3.log", {}, std::nullopt, Utils::parseTime("2023-01-01 10:06:00").value(), std::nullopt, "105"));

        analyzer.replaceEntries(baseEntries);
    }
};
