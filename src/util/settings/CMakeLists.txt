# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal settings manager (namespace gam::util::settings). Layered on
# top of util: settings links util, and util never links settings.
# Linked into libopengam and gamUnittests. Not installed and not part
# of the public C ABI.

add_library(settings STATIC
    gam_settings.cpp
)

set_target_properties(settings PROPERTIES
    OUTPUT_NAME settings
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(settings
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so settings can be linked into it.
target_compile_options(settings PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_link_libraries(settings PUBLIC util)
