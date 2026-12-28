// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef I_LOG_PARSER_FACTORY_H
#define I_LOG_PARSER_FACTORY_H

#include <memory>
#include <string_view>

#include "core/log/parser.h" // For ILogParser
#include "config/core.h" // For LogAnalyzerSettings

class ILogParserFactory {
public:
    virtual ~ILogParserFactory() = default;
    virtual std::unique_ptr<ILogParser> createParser(const LogAnalyzerSettings& settings) = 0;
    virtual std::string_view getFormatIdentifier() const = 0; // e.g., "regex", "json", "syslog"
};

#endif // I_LOG_PARSER_FACTORY_H
