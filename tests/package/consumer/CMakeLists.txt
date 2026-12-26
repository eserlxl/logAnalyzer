# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)
project(loganalyzer_package_consumer LANGUAGES CXX)

if(NOT DEFINED EXPECTED_VERSION OR "${EXPECTED_VERSION}" STREQUAL "")
    message(FATAL_ERROR "EXPECTED_VERSION must be defined")
endif()

find_package(logAnalyzer ${EXPECTED_VERSION} EXACT CONFIG REQUIRED)

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE logAnalyzer::LogAnalyzerLib)
