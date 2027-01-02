# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal settings manager (namespace gam::util::settings). Layered on
# top of util: settings links util, and util never links settings.
# Linked into libopengam and gamUnittests. Not installed and not part
# of the public C ABI.

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(GAM_SETTINGS_CODEGEN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/codegen")
set(GAM_SETTINGS_GENERATED_DIR "${CMAKE_SOURCE_DIR}/generated")
set(GAM_SETTINGS_GENERATED_HEADER "${GAM_SETTINGS_GENERATED_DIR}/gam_settings_generated.h")
set(GAM_SETTINGS_GENERATED_SOURCE "${GAM_SETTINGS_GENERATED_DIR}/gam_settings_generated.cpp")

set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${GAM_SETTINGS_CODEGEN_DIR}/settings.json"
    "${GAM_SETTINGS_CODEGEN_DIR}/settings_codegen.py"
)

file(MAKE_DIRECTORY "${GAM_SETTINGS_GENERATED_DIR}")
execute_process(
    COMMAND ${Python3_EXECUTABLE} "${GAM_SETTINGS_CODEGEN_DIR}/settings_codegen.py"
            --input "${GAM_SETTINGS_CODEGEN_DIR}/settings.json"
            --outdir "${GAM_SETTINGS_GENERATED_DIR}"
    RESULT_VARIABLE GAM_SETTINGS_CODEGEN_RESULT
)
if(NOT GAM_SETTINGS_CODEGEN_RESULT EQUAL 0)
    message(FATAL_ERROR "Failed to generate OpenGAM settings sources")
endif()

add_custom_command(
    OUTPUT "${GAM_SETTINGS_GENERATED_HEADER}" "${GAM_SETTINGS_GENERATED_SOURCE}"
    COMMAND ${Python3_EXECUTABLE} "${GAM_SETTINGS_CODEGEN_DIR}/settings_codegen.py"
            --input "${GAM_SETTINGS_CODEGEN_DIR}/settings.json"
            --outdir "${GAM_SETTINGS_GENERATED_DIR}"
    DEPENDS "${GAM_SETTINGS_CODEGEN_DIR}/settings.json"
            "${GAM_SETTINGS_CODEGEN_DIR}/settings_codegen.py"
    COMMENT "Generating OpenGAM settings from settings.json"
    VERBATIM
)

add_custom_target(gam_settings_codegen
    DEPENDS "${GAM_SETTINGS_GENERATED_HEADER}" "${GAM_SETTINGS_GENERATED_SOURCE}"
)

add_library(settings STATIC
    gam_settings.cpp
    "${GAM_SETTINGS_GENERATED_SOURCE}"
)
add_dependencies(settings gam_settings_codegen)

set_target_properties(settings PROPERTIES
    OUTPUT_NAME settings
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

set_source_files_properties(
    "${GAM_SETTINGS_GENERATED_HEADER}"
    "${GAM_SETTINGS_GENERATED_SOURCE}"
    PROPERTIES GENERATED ON
)

target_include_directories(settings
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${GAM_SETTINGS_GENERATED_DIR}>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so settings can be linked into it.
target_compile_options(settings PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_link_libraries(settings PUBLIC util)
