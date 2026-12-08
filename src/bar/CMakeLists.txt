# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal BAR window types (namespace gam::bar). Linked into
# libopengam and gamUnittests. Not installed and not part of the public
# C ABI.

add_library(bar STATIC
    gam_bar.cpp
)

set_target_properties(bar PROPERTIES
    OUTPUT_NAME bar
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(bar
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so bar can be linked into it.
target_compile_options(bar PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_link_libraries(bar PUBLIC util memory gmmu)
