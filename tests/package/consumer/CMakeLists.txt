# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)
project(loganalyzer_package_consumer LANGUAGES CXX)

find_package(logAnalyzer CONFIG REQUIRED)

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE logAnalyzer::LogAnalyzerLib)
