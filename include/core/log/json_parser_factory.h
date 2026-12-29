// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef JSON_LOG_PARSER_FACTORY_H
#define JSON_LOG_PARSER_FACTORY_H

#include "core/log/i_parser_factory.h"
#include "json_parser.h" // For JsonLogParser

class JsonLogParserFactory : public ILogParserFactory {
public:
    std::unique_ptr<ILogParser> createParser(const LogAnalyzerSettings& settings) override {
        for (const auto& mapping : settings.fieldMappings) {
            if (mapping.key && !mapping.compileKvPattern()) return nullptr; // As for text input
        }
        return std::make_unique<JsonLogParser>(
            settings.customLogLevelMappings,
            settings.parserErrorAction.value_or(ParserErrorAction::Warn),
            std::nullopt,
            settings.exportSettings.usesRawText(),
            settings.fieldMappings
        );
    }

    std::string_view getFormatIdentifier() const override { return "json"; }
};

#endif // JSON_LOG_PARSER_FACTORY_H
