# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal command-processor types (namespace gam::cp). Linked into
# libopengam and gamUnittests. Not installed and not part of the public
# C ABI.

add_library(cp STATIC
    gam_channel.cpp
    gam_cmd_processor.cpp
    gam_context.cpp
)

set_target_properties(cp PROPERTIES
    OUTPUT_NAME cp
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(cp
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so cp can be linked into it.
target_compile_options(cp PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_link_libraries(cp PUBLIC gmmu)
