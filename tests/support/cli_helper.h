// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2024 Eser KUBALI

#pragma once

#include <gtest/gtest.h>
#include <vector>
#include <string>
#include <optional>
#include "config/cli.h"
#include "config/core.h"
#include "config/settings.h"

class CLIConfigTest : public ::testing::Test {
protected:
    auto parse(std::vector<std::string> args) {
        std::vector<const char*> argv;
        for (const auto& arg : args) {
            argv.push_back(arg.c_str());
        }
        return CLIConfig::parseCLI(static_cast<int>(argv.size()), argv.data());
    }
};
