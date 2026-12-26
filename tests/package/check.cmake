# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Eser KUBALI

if(NOT DEFINED BUILD_DIR OR NOT DEFINED SOURCE_DIR OR NOT DEFINED CXX_COMPILER)
    message(FATAL_ERROR "BUILD_DIR, SOURCE_DIR, and CXX_COMPILER must be defined")
endif()

if(DEFINED ENV{TMPDIR} AND NOT "$ENV{TMPDIR}" STREQUAL "")
    set(_tmp_base "$ENV{TMPDIR}")
else()
    set(_tmp_base "/tmp")
endif()

string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" _suffix)
set(_tmp_root "${_tmp_base}/loganalyzer-pkg-check-${_suffix}")
set(_install_prefix "${_tmp_root}/install")
set(_consumer_build "${_tmp_root}/build")
file(MAKE_DIRECTORY "${_tmp_root}")

macro(_fail_and_cleanup msg)
    file(REMOVE_RECURSE "${_tmp_root}")
    message(FATAL_ERROR "${msg}")
endmacro()

execute_process(
    COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${_install_prefix}"
    RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
    _fail_and_cleanup("cmake --install failed with exit code ${_rc}")
endif()

if(DEFINED EXPECTED_VERSION AND NOT "${EXPECTED_VERSION}" STREQUAL "")
    if(DEFINED BIN_DIR AND NOT "${BIN_DIR}" STREQUAL "")
        set(_installed_bin "${_install_prefix}/${BIN_DIR}/logAnalyzer")
    else()
        set(_installed_bin "${_install_prefix}/bin/logAnalyzer")
    endif()
    execute_process(
        COMMAND "${_installed_bin}" --version
        RESULT_VARIABLE _rc
        OUTPUT_VARIABLE _ver_out
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(NOT _rc EQUAL 0 OR NOT "${_ver_out}" STREQUAL "${EXPECTED_VERSION}")
        _fail_and_cleanup("Installed logAnalyzer --version returned '${_ver_out}' (rc=${_rc}), expected '${EXPECTED_VERSION}'")
    endif()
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
)
# A nlohmann_json package outside the default places was found through settings that the consumer does not have.
if(IS_DIRECTORY "${JSON_DIR}")
    list(APPEND _configure_cmd "-Dnlohmann_json_DIR=${JSON_DIR}")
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
