# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)

if(NOT DEFINED BUILD_DIR OR NOT DEFINED SOURCE_DIR OR NOT DEFINED CXX_COMPILER OR NOT DEFINED EXPECTED_VERSION OR "${EXPECTED_VERSION}" STREQUAL "")
    message(FATAL_ERROR "BUILD_DIR, SOURCE_DIR, CXX_COMPILER, and EXPECTED_VERSION must be defined")
endif()

# Absolute library and header paths in the exported target would refer to the live installation.
if(WIN32 OR NOT IS_ABSOLUTE "${INSTALL_PREFIX}" OR IS_ABSOLUTE "${LIB_DIR}" OR IS_ABSOLUTE "${INCLUDE_DIR}")
    message(STATUS "Cannot isolate package installation with this layout")
    return()
endif()
foreach(_dir IN ITEMS "${INSTALL_PREFIX}" "${BIN_DIR}" "${LIB_DIR}" "${INCLUDE_DIR}" "${DATA_DIR}")
    if(_dir MATCHES "(^|/)[.][.](/|$)|[$]<|;")
        message(STATUS "Cannot isolate package installation with destination '${_dir}'")
        return()
    endif()
endforeach()

if(DEFINED ENV{TMPDIR} AND NOT "$ENV{TMPDIR}" STREQUAL "")
    set(_tmp_base "$ENV{TMPDIR}")
else()
    set(_tmp_base "/tmp")
endif()

string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" _suffix)
set(_tmp_root "${_tmp_base}/loganalyzer-pkg-check-${_suffix}")
set(_stage "${_tmp_root}/stage")
set(_install_prefix "${_stage}${INSTALL_PREFIX}")
set(_consumer_build "${_tmp_root}/build")
file(MAKE_DIRECTORY "${_tmp_root}")

if(CONFIG)
    set(_config_args --config "${CONFIG}")
    set(_test_config -C "${CONFIG}")
endif()

macro(_fail_and_cleanup msg)
    file(REMOVE_RECURSE "${_tmp_root}")
    message(FATAL_ERROR "${msg}")
endmacro()

function(_stage_install build_dir stage bin_dir)
    # DESTDIR does not redirect the manifest that CMake writes in the build tree.
    set(_manifest "${build_dir}/install_manifest.txt")
    if(EXISTS "${_manifest}")
        file(SHA256 "${_manifest}" _before)
        file(RENAME "${_manifest}" "${_manifest}.${_suffix}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env "DESTDIR=${stage}"
                "${CMAKE_COMMAND}" --install "${build_dir}" --prefix "${INSTALL_PREFIX}" ${_config_args}
        RESULT_VARIABLE _rc
    )
    if(DEFINED _before)
        file(RENAME "${_manifest}.${_suffix}" "${_manifest}")
        file(SHA256 "${_manifest}" _after)
        if(NOT _before STREQUAL _after)
            _fail_and_cleanup("Installation changed ${_manifest}")
        endif()
    else()
        file(REMOVE "${_manifest}")
    endif()
    if(NOT _rc EQUAL 0)
        _fail_and_cleanup("cmake --install failed with exit code ${_rc}")
    endif()

    cmake_path(ABSOLUTE_PATH bin_dir BASE_DIRECTORY "${INSTALL_PREFIX}")
    set(_installed_bin "${stage}${bin_dir}/logAnalyzer" PARENT_SCOPE)
endfunction()

set(_probe "${_tmp_root}/probe")
file(WRITE "${_probe}/live/bin/logAnalyzer" "existing executable")
file(WRITE "${_probe}/CMakeLists.txt" [=[
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI
cmake_minimum_required(VERSION 3.21)
project(absolute_destination NONE)
install(FILES CMakeLists.txt DESTINATION "${CMAKE_CURRENT_SOURCE_DIR}/live/bin" RENAME logAnalyzer)
]=])
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${_probe}" -B "${_probe}/build" RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    _fail_and_cleanup("Absolute destination configure failed")
endif()
file(WRITE "${_probe}/build/install_manifest.txt" "previous installation\r\n")
_stage_install("${_probe}/build" "${_probe}/stage" "${_probe}/live/bin")
file(READ "${_probe}/live/bin/logAnalyzer" _marker)
if(NOT _marker STREQUAL "existing executable" OR NOT EXISTS "${_installed_bin}"
        OR NOT _installed_bin STREQUAL "${_probe}/stage${_probe}/live/bin/logAnalyzer")
    _fail_and_cleanup("Absolute destination was not staged")
endif()

set(_destdir "${_tmp_root}/destdir")
_stage_install("${BUILD_DIR}" "${_destdir}" "${BIN_DIR}")
file(RENAME "${_destdir}" "${_stage}")
cmake_path(RELATIVE_PATH _installed_bin BASE_DIRECTORY "${_destdir}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH "${_stage}/${_installed_bin}" --version
    WORKING_DIRECTORY "${_tmp_root}"
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _ver_out
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT _rc EQUAL 0 OR NOT "${_ver_out}" STREQUAL "${EXPECTED_VERSION}")
    _fail_and_cleanup("Installed logAnalyzer --version returned '${_ver_out}' (rc=${_rc}), expected '${EXPECTED_VERSION}'")
endif()

set(_configure_args -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF)
if(DEFINED GENERATOR AND NOT "${GENERATOR}" STREQUAL "")
    list(APPEND _configure_args -G "${GENERATOR}")
endif()
if(NOT IS_DIRECTORY "${JSON_DIR}")
    cmake_path(ABSOLUTE_PATH DATA_DIR BASE_DIRECTORY "${INSTALL_PREFIX}")
    set(JSON_DIR "${_stage}${DATA_DIR}/cmake/nlohmann_json")
endif()
list(APPEND _configure_args "-Dnlohmann_json_DIR=${JSON_DIR}")
set(_project_deps -DLOGANALYZER_OFFLINE_DEPS=ON "-DCLI11_DIR=${CLI11_DIR}"
    "-DLOGANALYZER_CLI11_SOURCE_DIR=${CLI11_SOURCE}")

if(CXX_COMPILER_ID STREQUAL "GNU")
    set(_gcc "${CXX_COMPILER}")
else()
    find_program(_gcc NAMES g++-16 g++)
endif()
if(_gcc AND GENERATOR MATCHES "Ninja|Makefiles")
    execute_process(COMMAND "${_gcc}" -dumpfullversion OUTPUT_VARIABLE _gcc_version ERROR_QUIET)
    if(_gcc_version VERSION_GREATER_EQUAL 14)
        set(_unity_build "${_tmp_root}/gcc-unity")
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -S "${PROJECT_DIR}" -B "${_unity_build}" ${_configure_args} ${_project_deps}
                    "-DCMAKE_CXX_COMPILER=${_gcc}" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
                    -DCMAKE_UNITY_BUILD=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
            RESULT_VARIABLE _rc
        )
        if(NOT _rc EQUAL 0)
            _fail_and_cleanup("GCC unity configure failed")
        endif()
        file(READ "${_unity_build}/compile_commands.json" _commands)
        if(NOT _commands MATCHES [=["file" *: *"[^"]*/src/analyzer/streaming[.]cpp"]=]
                OR NOT _commands MATCHES "LogAnalyzerLib[.]dir/[^\"]*Unity/")
            _fail_and_cleanup("GCC must compile streaming.cpp separately from the unity sources")
        endif()
    endif()
endif()
list(APPEND _configure_args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
if(CONFIG)
    if(MULTI_CONFIG)
        list(APPEND _configure_args "-DCMAKE_CONFIGURATION_TYPES=${CONFIG}")
    else()
        list(APPEND _configure_args "-DCMAKE_BUILD_TYPE=${CONFIG}")
    endif()
endif()

set(_host "${_tmp_root}/host")
file(WRITE "${_host}/src/sample.cpp" "// SPDX-License-Identifier: GPL-3.0-or-later\n// Copyright (c) 2026 Eser KUBALI\nint   sample;\n")
file(SHA256 "${_host}/src/sample.cpp" _original)
file(WRITE "${_host}/provider/CMakeLists.txt" [=[
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI
# Keep the imported names local so the parent can expose aliases with the same names.
find_package(GTest 1.14 CONFIG REQUIRED)
foreach(name IN ITEMS gtest gtest_main gmock)
    add_library(${name} INTERFACE)
    target_link_libraries(${name} INTERFACE GTest::${name})
endforeach()
]=])
file(WRITE "${_host}/CMakeLists.txt" [=[
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI
cmake_minimum_required(VERSION 3.21)
project(host LANGUAGES CXX)
include(CTest)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(BUILD_SHARED_LIBS ON)
    set(CMAKE_INSTALL_BINDIR tools/bin)
    set(CMAKE_INSTALL_LIBDIR lib64)
    if(METHOD STREQUAL "FetchContent")
        set(CMAKE_INSTALL_RPATH "$ORIGIN/custom")
    endif()
endif()
if(METHOD STREQUAL "FetchContent")
    if(IS_DIRECTORY "${GTest_DIR}")
        add_subdirectory(provider)
        foreach(name IN ITEMS gtest gtest_main gmock)
            add_library(GTest::${name} ALIAS ${name})
        endforeach()
    endif()
    include(FetchContent)
    FetchContent_Declare(logAnalyzer SOURCE_DIR "${PROJECT_DIR}")
    FetchContent_MakeAvailable(logAnalyzer)
else()
    if(IS_DIRECTORY "${GTest_DIR}")
        find_package(GTest 1.14 CONFIG REQUIRED)
    endif()
    add_subdirectory("${PROJECT_DIR}" logAnalyzer)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    get_target_property(rpath logAnalyzer INSTALL_RPATH)
    if((DEFINED CMAKE_INSTALL_RPATH AND NOT rpath STREQUAL CMAKE_INSTALL_RPATH)
            OR (NOT DEFINED CMAKE_INSTALL_RPATH AND NOT rpath STREQUAL "$ORIGIN/../../lib64"))
        message(FATAL_ERROR "Unexpected CLI install RPATH '${rpath}'")
    endif()
endif()
if(DEFINED CLANG_FORMAT_BIN)
    message(FATAL_ERROR "Dependency searched for the host's formatter")
endif()
if(NOT TARGET logAnalyzer::LogAnalyzerLib)
    message(FATAL_ERROR "Embedded library lacks the target name of the installed package")
endif()
add_custom_target(format)
add_executable(provider_test "${PROJECT_DIR}/tests/core/case_insensitive_less.cpp")
target_compile_features(provider_test PRIVATE cxx_std_23)
target_include_directories(provider_test PRIVATE "${PROJECT_DIR}/include")
get_target_property(provider_libs core_case_insensitive_less LINK_LIBRARIES)
list(REMOVE_ITEM provider_libs LogAnalyzerLib)
target_link_libraries(provider_test PRIVATE ${provider_libs})
add_custom_target(check_provider COMMAND provider_test)
get_target_property(includes analyzer_stream INCLUDE_DIRECTORIES)
get_target_property(definitions config_core_documented_example COMPILE_DEFINITIONS)
if(NOT PROJECT_DIR IN_LIST includes
        OR NOT "LOGANALYZER_SOURCE_DIR=\"${PROJECT_DIR}\"" IN_LIST definitions
        OR NOT "LOGANALYZER_TEST_DATA_DIR=\"${PROJECT_DIR}/tests/data\"" IN_LIST definitions)
    message(FATAL_ERROR "Embedded tests use the wrong source or fixture directory")
endif()
]=])
foreach(_method IN ITEMS add_subdirectory FetchContent)
    set(_host_build "${_tmp_root}/${_method}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -S "${_host}" -B "${_host_build}" ${_configure_args}
                "-DPROJECT_DIR=${PROJECT_DIR}" "-DMETHOD=${_method}" -DBUILD_TESTING=ON
                ${_project_deps} "-DGTest_DIR=${GTest_DIR}" "-DLOGANALYZER_GTEST_SOURCE_DIR=${GTEST_SOURCE}"
        RESULT_VARIABLE _rc
    )
    if(NOT _rc EQUAL 0)
        _fail_and_cleanup("${_method} host configure failed")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" --build "${_host_build}" ${_config_args} --target format check_provider -j2
        RESULT_VARIABLE _rc
    )
    if(NOT _rc EQUAL 0)
        _fail_and_cleanup("${_method} host format or GoogleTest check failed")
    endif()
    file(SHA256 "${_host}/src/sample.cpp" _formatted)
    if(NOT _original STREQUAL _formatted)
        _fail_and_cleanup("${_method} changed the host's source")
    endif()
endforeach()

if(IS_DIRECTORY "${CLI11_DIR}")
    list(APPEND _configure_args "-DCLI11_DIR=${CLI11_DIR}")
else()
    list(APPEND _configure_args -DCMAKE_DISABLE_FIND_PACKAGE_CLI11=ON)
endif()
cmake_path(SET _expected_include_dir NORMALIZE "${_install_prefix}/${INCLUDE_DIR}/logAnalyzer")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${_consumer_build}" ${_configure_args}
            "-DCMAKE_PREFIX_PATH=${_install_prefix}"
            "-DlogAnalyzer_DIR=${_install_prefix}/${LIB_DIR}/cmake/logAnalyzer"
            "-DEXPECTED_INCLUDE_DIR=${_expected_include_dir}"
            "-DEXPECTED_VERSION=${EXPECTED_VERSION}"
    RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
    _fail_and_cleanup("Consumer configure failed with exit code ${_rc}")
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${_consumer_build}" ${_config_args}
    RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
    _fail_and_cleanup("Consumer build failed with exit code ${_rc}")
endif()

execute_process(
    COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${_consumer_build}" ${_test_config} --no-tests=error --verbose
    RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
    _fail_and_cleanup("Consumer tests failed with exit code ${_rc}")
endif()

file(REMOVE_RECURSE "${_tmp_root}")
