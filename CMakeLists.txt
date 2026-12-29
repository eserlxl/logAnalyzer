# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)
project(logAnalyzer VERSION 1.0.0 LANGUAGES CXX)

# Prevent in-source builds
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are not allowed. Please create a separate build directory (e.g., mkdir build && cd build && cmake ..).")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

option(ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(ENABLE_COVERAGE "Enable code coverage instrumentation" OFF)

option(LOGANALYZER_FETCH_DEPS "Fetch third-party dependencies with FetchContent when not found locally" ON)
option(LOGANALYZER_OFFLINE_DEPS "Disallow network dependency fetches; use system packages or local mirror/source dirs" OFF)
set(LOGANALYZER_DEPS_MIRROR_DIR "" CACHE PATH "Local mirror root containing nlohmann_json/, cli11/, and googletest/ source trees")
set(LOGANALYZER_NLOHMANN_JSON_SOURCE_DIR "" CACHE PATH "Local source directory override for nlohmann_json")
set(LOGANALYZER_CLI11_SOURCE_DIR "" CACHE PATH "Local source directory override for CLI11")
set(LOGANALYZER_GTEST_SOURCE_DIR "" CACHE PATH "Local source directory override for googletest")

include(FetchContent)
include(CMakePackageConfigHelpers)
include(cmake/compiler_settings.cmake)

# nlohmann_json
find_package(nlohmann_json 3.11.3 QUIET CONFIG)
if(NOT TARGET nlohmann_json::nlohmann_json)
    if(LOGANALYZER_FETCH_DEPS)
        set(_nlohmann_json_source_dir "")
        if(LOGANALYZER_NLOHMANN_JSON_SOURCE_DIR)
            if(NOT EXISTS "${LOGANALYZER_NLOHMANN_JSON_SOURCE_DIR}/CMakeLists.txt")
                message(FATAL_ERROR "LOGANALYZER_NLOHMANN_JSON_SOURCE_DIR does not contain CMakeLists.txt: ${LOGANALYZER_NLOHMANN_JSON_SOURCE_DIR}")
            endif()
            set(_nlohmann_json_source_dir "${LOGANALYZER_NLOHMANN_JSON_SOURCE_DIR}")
        elseif(LOGANALYZER_DEPS_MIRROR_DIR AND EXISTS "${LOGANALYZER_DEPS_MIRROR_DIR}/nlohmann_json/CMakeLists.txt")
            set(_nlohmann_json_source_dir "${LOGANALYZER_DEPS_MIRROR_DIR}/nlohmann_json")
        elseif(EXISTS "${CMAKE_SOURCE_DIR}/_deps/nlohmann_json-src/CMakeLists.txt")
            set(_nlohmann_json_source_dir "${CMAKE_SOURCE_DIR}/_deps/nlohmann_json-src")
        elseif(EXISTS "${CMAKE_SOURCE_DIR}/build/_deps/nlohmann_json-src/CMakeLists.txt")
            set(_nlohmann_json_source_dir "${CMAKE_SOURCE_DIR}/build/_deps/nlohmann_json-src")
        endif()

        if(_nlohmann_json_source_dir)
            FetchContent_Declare(
                nlohmann_json
                SOURCE_DIR "${_nlohmann_json_source_dir}"
            )
        elseif(LOGANALYZER_OFFLINE_DEPS)
            message(FATAL_ERROR "nlohmann_json was not found and offline mode is enabled. Provide system package, LOGANALYZER_NLOHMANN_JSON_SOURCE_DIR, or LOGANALYZER_DEPS_MIRROR_DIR.")
        else()
            FetchContent_Declare(
                nlohmann_json
                GIT_REPOSITORY https://github.com/nlohmann/json.git
                GIT_TAG v3.11.3
            )
        endif()
        set(JSON_Install ON CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(nlohmann_json)
    else()
        message(FATAL_ERROR "nlohmann_json was not found. Install it locally or enable LOGANALYZER_FETCH_DEPS.")
    endif()
endif()

# CLI11
find_package(CLI11 2.6.0 QUIET CONFIG)
if(NOT TARGET CLI11::CLI11)
    if(LOGANALYZER_FETCH_DEPS)
        set(_cli11_source_dir "")
        if(LOGANALYZER_CLI11_SOURCE_DIR)
            if(NOT EXISTS "${LOGANALYZER_CLI11_SOURCE_DIR}/CMakeLists.txt")
                message(FATAL_ERROR "LOGANALYZER_CLI11_SOURCE_DIR does not contain CMakeLists.txt: ${LOGANALYZER_CLI11_SOURCE_DIR}")
            endif()
            set(_cli11_source_dir "${LOGANALYZER_CLI11_SOURCE_DIR}")
        elseif(LOGANALYZER_DEPS_MIRROR_DIR AND EXISTS "${LOGANALYZER_DEPS_MIRROR_DIR}/cli11/CMakeLists.txt")
            set(_cli11_source_dir "${LOGANALYZER_DEPS_MIRROR_DIR}/cli11")
        elseif(EXISTS "${CMAKE_SOURCE_DIR}/_deps/cli11-src/CMakeLists.txt")
            set(_cli11_source_dir "${CMAKE_SOURCE_DIR}/_deps/cli11-src")
        elseif(EXISTS "${CMAKE_SOURCE_DIR}/build/_deps/cli11-src/CMakeLists.txt")
            set(_cli11_source_dir "${CMAKE_SOURCE_DIR}/build/_deps/cli11-src")
        endif()

        if(_cli11_source_dir)
            FetchContent_Declare(
                cli11
                SOURCE_DIR "${_cli11_source_dir}"
            )
        elseif(LOGANALYZER_OFFLINE_DEPS)
            message(FATAL_ERROR "CLI11 was not found and offline mode is enabled. Provide system package, LOGANALYZER_CLI11_SOURCE_DIR, or LOGANALYZER_DEPS_MIRROR_DIR.")
        else()
            FetchContent_Declare(
                cli11
                GIT_REPOSITORY https://github.com/CLIUtils/CLI11.git
                GIT_TAG v2.6.0
            )
        endif()
        FetchContent_MakeAvailable(cli11)
    else()
        message(FATAL_ERROR "CLI11 was not found. Install it locally or enable LOGANALYZER_FETCH_DEPS.")
    endif()
endif()

include(CTest)

# GoogleTest
if(BUILD_TESTING)
    # A parent project can bring its own; the installed package refuses to join its targets.
    if(NOT TARGET GTest::gtest)
        find_package(GTest 1.14.0 QUIET CONFIG)
    endif()
    if(NOT TARGET GTest::gtest AND NOT TARGET gtest)
        if(LOGANALYZER_FETCH_DEPS)
            set(_gtest_source_dir "")
            if(LOGANALYZER_GTEST_SOURCE_DIR)
                if(NOT EXISTS "${LOGANALYZER_GTEST_SOURCE_DIR}/CMakeLists.txt")
                    message(FATAL_ERROR "LOGANALYZER_GTEST_SOURCE_DIR does not contain CMakeLists.txt: ${LOGANALYZER_GTEST_SOURCE_DIR}")
                endif()
                set(_gtest_source_dir "${LOGANALYZER_GTEST_SOURCE_DIR}")
            elseif(LOGANALYZER_DEPS_MIRROR_DIR AND EXISTS "${LOGANALYZER_DEPS_MIRROR_DIR}/googletest/CMakeLists.txt")
                set(_gtest_source_dir "${LOGANALYZER_DEPS_MIRROR_DIR}/googletest")
            elseif(EXISTS "${CMAKE_SOURCE_DIR}/_deps/googletest-src/CMakeLists.txt")
                set(_gtest_source_dir "${CMAKE_SOURCE_DIR}/_deps/googletest-src")
            elseif(EXISTS "${CMAKE_SOURCE_DIR}/build/_deps/googletest-src/CMakeLists.txt")
                set(_gtest_source_dir "${CMAKE_SOURCE_DIR}/build/_deps/googletest-src")
            endif()

            # For Windows: Prevent overriding the parent project's compiler/linker settings
            set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
            # Keep fetched GoogleTest out of the install tree; tests still build and link against it.
            set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
            if(_gtest_source_dir)
                FetchContent_Declare(
                    googletest
                    SOURCE_DIR "${_gtest_source_dir}"
                )
            elseif(LOGANALYZER_OFFLINE_DEPS)
                message(FATAL_ERROR "GTest was not found and offline mode is enabled. Provide system package, LOGANALYZER_GTEST_SOURCE_DIR, or LOGANALYZER_DEPS_MIRROR_DIR.")
            else()
                FetchContent_Declare(
                    googletest
                    GIT_REPOSITORY https://github.com/google/googletest.git
                    GIT_TAG v1.14.0
                )
            endif()
            FetchContent_MakeAvailable(googletest)
        else()
            message(FATAL_ERROR "GTest was not found. Install it locally or enable LOGANALYZER_FETCH_DEPS.")
        endif()
    endif()
    include(GoogleTest)

    if(NOT MSVC)
        foreach(_target IN ITEMS gtest gtest_main)
            if(TARGET ${_target})
                get_target_property(_type ${_target} TYPE)
                get_target_property(_imported ${_target} IMPORTED)
                get_target_property(_alias ${_target} ALIASED_TARGET)
                if(NOT _imported AND NOT _alias AND NOT _type STREQUAL "INTERFACE_LIBRARY")
                    target_compile_options(${_target} PRIVATE -Wno-character-conversion)
                endif()
            endif()
        endforeach()
    endif()
endif()

# Library source files
set(LIB_SOURCES
    src/analyzer/log/loader.cpp
    src/stats/analyzer.cpp
    src/analyzer/core.cpp
    src/filter/analyzer.cpp
    src/analyzer/streaming.cpp
    src/config/core.cpp
    src/config/json.cpp
    src/config/validation.cpp
    src/config/utils.cpp
    src/config/cli.cpp
    src/config/cli_helpers.cpp
    src/core/log/parser.cpp
    src/core/log/known_formats.cpp
    src/core/log/parser_utils.cpp
    src/core/log/json_parser.cpp
    src/core/log/types.cpp
    src/export/core.cpp
    src/export/json.cpp
    src/export/xml.cpp
    src/export/csv.cpp
    src/export/text.cpp
    src/filter/enum_string_conversions.cpp
    src/filter/expression.cpp
    src/filter/concrete_filters.cpp
    src/filter/condition_evaluation.cpp
    src/filter/parser.cpp
    src/stats/core.cpp
    src/utils/ip_address.cpp
    src/utils/version.cpp
    src/utils/time.cpp
    src/utils/time_parser.cpp
    src/utils/string.cpp
    src/utils/core.cpp
)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # GCC diagnoses coroutine frame members with internal linkage in unity translation units.
    set_source_files_properties(src/analyzer/streaming.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
endif()

add_library(LogAnalyzerLib ${LIB_SOURCES})
add_library(logAnalyzer::LogAnalyzerLib ALIAS LogAnalyzerLib)
loganalyzer_apply_sanitizers_and_coverage(LogAnalyzerLib)
target_compile_features(LogAnalyzerLib PUBLIC cxx_std_23)
target_compile_definitions(LogAnalyzerLib PRIVATE PROJECT_VERSION="${PROJECT_VERSION}")
target_include_directories(LogAnalyzerLib
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(LogAnalyzerLib
    PUBLIC
        $<BUILD_INTERFACE:nlohmann_json::nlohmann_json>
    PRIVATE
        $<BUILD_INTERFACE:CLI11::CLI11>
)

# Warnings do not stop the build: other compilers and build types can print new ones. CMAKE_COMPILE_WARNING_AS_ERROR does.
if(MSVC)
    target_compile_options(LogAnalyzerLib PRIVATE /W4)
else()
    # GCC takes the memory of an inlined std::generator for one that operator delete must not free.
    target_compile_options(LogAnalyzerLib PRIVATE -Wall -Wextra -Wpedantic -Wno-uninitialized
        $<$<CXX_COMPILER_ID:GNU>:-Wno-mismatched-new-delete>)
endif()
# GCC prints a note about long double for every file that includes filter/condition.h.
target_compile_options(LogAnalyzerLib PUBLIC $<$<CXX_COMPILER_ID:GNU>:-Wno-psabi>)

# Main executable
add_executable(logAnalyzer src/main.cpp)
target_link_libraries(logAnalyzer PRIVATE LogAnalyzerLib)
loganalyzer_apply_sanitizers_and_coverage(logAnalyzer)
if(MSVC)
    target_compile_options(logAnalyzer PRIVATE /W4)
else()
    target_compile_options(logAnalyzer PRIVATE -Wall -Wextra -Wpedantic -Wno-uninitialized)
endif()

# Formatting target
if(PROJECT_IS_TOP_LEVEL)
    find_program(CLANG_FORMAT_BIN "clang-format")
    if(CLANG_FORMAT_BIN)
        file(GLOB_RECURSE ALL_CPP_FILES "${PROJECT_SOURCE_DIR}/src/*.cpp" "${PROJECT_SOURCE_DIR}/include/*.h")
        add_custom_target(format
            COMMAND ${CLANG_FORMAT_BIN} -i ${ALL_CPP_FILES}
            WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
            COMMENT "Formatting C++ source code with clang-format"
        )
    else()
        message(WARNING "clang-format not found. 'format' target will not be available.")
    endif()
endif()

# Installation
include(GNUInstallDirs)
set(LOGANALYZER_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/logAnalyzer")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND BUILD_SHARED_LIBS
        AND NOT DEFINED CMAKE_INSTALL_RPATH AND NOT CMAKE_SKIP_RPATH AND NOT CMAKE_SKIP_INSTALL_RPATH)
    file(RELATIVE_PATH _lib_from_bin "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
    set_property(TARGET logAnalyzer PROPERTY INSTALL_RPATH "$ORIGIN/${_lib_from_bin}")
endif()

install(TARGETS logAnalyzer
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(TARGETS LogAnalyzerLib
    EXPORT logAnalyzerTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/logAnalyzer
)
# Names such as core/ and utils/ are too general for a shared include directory.
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/logAnalyzer)

get_target_property(_library_type LogAnalyzerLib TYPE)
get_target_property(_cli11_type CLI11::CLI11 TYPE)
set(LOGANALYZER_NEEDS_CLI11 OFF)
if(_library_type STREQUAL "STATIC_LIBRARY" AND NOT _cli11_type STREQUAL "INTERFACE_LIBRARY")
    set(LOGANALYZER_NEEDS_CLI11 ON)
    # CLI11 disables its install rules as a subproject. Expose the local build to the package test.
    if(BUILD_TESTING AND NOT CLI11_DIR AND TARGET CLI11)
        set(CLI11_DIR "${CMAKE_CURRENT_BINARY_DIR}/tests/CLI11")
        export(TARGETS CLI11 NAMESPACE CLI11:: FILE "${CLI11_DIR}/CLI11Config.cmake")
        get_directory_property(_cli11_version DIRECTORY "${CLI11_SOURCE_DIR}" DEFINITION PROJECT_VERSION)
        write_basic_package_version_file("${CLI11_DIR}/CLI11ConfigVersion.cmake"
            VERSION "${_cli11_version}" COMPATIBILITY SameMajorVersion)
    endif()
endif()

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/config.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/logAnalyzerConfig.cmake"
    INSTALL_DESTINATION "${LOGANALYZER_INSTALL_CMAKEDIR}"
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/logAnalyzerConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(EXPORT logAnalyzerTargets
    FILE logAnalyzerTargets.cmake
    NAMESPACE logAnalyzer::
    DESTINATION "${LOGANALYZER_INSTALL_CMAKEDIR}"
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/logAnalyzerConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/logAnalyzerConfigVersion.cmake"
    DESTINATION "${LOGANALYZER_INSTALL_CMAKEDIR}"
)

# Enable testing
if(BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()
