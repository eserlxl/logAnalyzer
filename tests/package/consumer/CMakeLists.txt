# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)
project(loganalyzer_package_consumer LANGUAGES CXX)

if(NOT DEFINED EXPECTED_VERSION OR "${EXPECTED_VERSION}" STREQUAL "")
    message(FATAL_ERROR "EXPECTED_VERSION must be defined")
endif()

find_package(logAnalyzer ${EXPECTED_VERSION} EXACT CONFIG REQUIRED)

get_target_property(_includes logAnalyzer::LogAnalyzerLib INTERFACE_INCLUDE_DIRECTORIES)
if(DEFINED EXPECTED_INCLUDE_DIR AND NOT _includes STREQUAL EXPECTED_INCLUDE_DIR)
    message(FATAL_ERROR "Expected only '${EXPECTED_INCLUDE_DIR}' in the installed include path, got '${_includes}'")
endif()

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE logAnalyzer::LogAnalyzerLib)

enable_testing()
add_test(NAME consumer COMMAND consumer)
# A matching PASS_REGULAR_EXPRESSION overrides the exit code, so check both independently.
add_test(NAME consumer_version COMMAND consumer)
string(REPLACE "." "[.]" _version_pattern "${EXPECTED_VERSION}")
set_tests_properties(consumer_version PROPERTIES PASS_REGULAR_EXPRESSION "^${_version_pattern}[\r\n]*$")
