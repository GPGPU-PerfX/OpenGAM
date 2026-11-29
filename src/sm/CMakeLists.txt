# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal Streaming Multiprocessor type (namespace gam::sm). Linked
# into libopengam and gamUnittests. Not installed and not part of the
# public C ABI.

add_library(sm STATIC
    gam_sm.cpp
)

set_target_properties(sm PROPERTIES
    OUTPUT_NAME sm
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(sm
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so sm can be linked into it.
target_compile_options(sm PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)
