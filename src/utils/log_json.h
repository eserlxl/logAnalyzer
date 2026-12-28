// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include <cstddef>
#include <nlohmann/json.hpp>
#include <string_view>

namespace Utils {

inline constexpr std::size_t maxLogJsonDepth = 256;

nlohmann::json parseLogJson(std::string_view text, bool allowExceptions = false);

} // namespace Utils
