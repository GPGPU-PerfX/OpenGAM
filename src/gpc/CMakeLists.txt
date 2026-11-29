# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal Graphics Processing Cluster type (namespace gam::gpc). Linked
# into libopengam and gamUnittests. Not installed and not part of the
# public C ABI.

add_library(gpc STATIC
    gam_gpc.cpp
)

set_target_properties(gpc PROPERTIES
    OUTPUT_NAME gpc
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(gpc
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so gpc can be linked into it.
target_compile_options(gpc PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_link_libraries(gpc PUBLIC tpc)
target_include_directories(gpc PRIVATE
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/util/settings>
)
