// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef REGEX_LOG_PARSER_FACTORY_H
#define REGEX_LOG_PARSER_FACTORY_H

#include "core/log/i_parser_factory.h"
#include "core/log/parser.h" // For DefaultLogParser

class RegexLogParserFactory : public ILogParserFactory {
public:
    std::unique_ptr<ILogParser> createParser(const LogAnalyzerSettings& settings) override {
        auto result = DefaultLogParser::create(
            settings.lineParsePattern,
            settings.fieldMappings,
            settings.customLogLevelMappings,
            settings.logEntryStartPattern,
            settings.caseSensitiveParsing,
            settings.parserErrorAction.value_or(ParserErrorAction::Warn),
            settings.maxMultilineBufferSize.value_or(DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE),
            true,
            std::nullopt,
            settings.exportSettings.usesRawText()
        );

        return result ? std::move(*result) : nullptr;
    }

    std::string_view getFormatIdentifier() const override { return "regex"; }
};

#endif // REGEX_LOG_PARSER_FACTORY_H
