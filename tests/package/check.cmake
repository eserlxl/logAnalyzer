# SPDX-License-Identifier: GPL-3.0-only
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
                "${CMAKE_COMMAND}" --install "${build_dir}" --prefix "${INSTALL_PREFIX}"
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
# SPDX-License-Identifier: GPL-3.0-only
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

_stage_install("${BUILD_DIR}" "${_stage}" "${BIN_DIR}")
execute_process(
    COMMAND "${_installed_bin}" --version
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _ver_out
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT _rc EQUAL 0 OR NOT "${_ver_out}" STREQUAL "${EXPECTED_VERSION}")
    _fail_and_cleanup("Installed logAnalyzer --version returned '${_ver_out}' (rc=${_rc}), expected '${EXPECTED_VERSION}'")
endif()

set(_configure_cmd
    "${CMAKE_COMMAND}"
    -S "${SOURCE_DIR}"
    -B "${_consumer_build}"
)
if(DEFINED GENERATOR AND NOT "${GENERATOR}" STREQUAL "")
    list(APPEND _configure_cmd -G "${GENERATOR}")
endif()
list(APPEND _configure_cmd
    "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
    "-DCMAKE_PREFIX_PATH=${_install_prefix}"
    "-DlogAnalyzer_DIR=${_install_prefix}/${LIB_DIR}/cmake/logAnalyzer"
    "-DEXPECTED_VERSION=${EXPECTED_VERSION}"
)
# A nlohmann_json package outside the default places was found through settings that the consumer does not have.
if(IS_DIRECTORY "${JSON_DIR}")
    list(APPEND _configure_cmd "-Dnlohmann_json_DIR=${JSON_DIR}")
else()
    cmake_path(ABSOLUTE_PATH DATA_DIR BASE_DIRECTORY "${INSTALL_PREFIX}")
    list(APPEND _configure_cmd "-Dnlohmann_json_DIR=${_stage}${DATA_DIR}/cmake/nlohmann_json")
endif()

execute_process(
    COMMAND ${_configure_cmd}
    RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
    _fail_and_cleanup("Consumer configure failed with exit code ${_rc}")
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${_consumer_build}"
    RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
    _fail_and_cleanup("Consumer build failed with exit code ${_rc}")
endif()

execute_process(
    COMMAND "${_consumer_build}/consumer"
    RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
    _fail_and_cleanup("Consumer execution failed with exit code ${_rc}")
endif()

file(REMOVE_RECURSE "${_tmp_root}")
