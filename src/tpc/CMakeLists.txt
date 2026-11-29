# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal Texture Processing Cluster type (namespace gam::tpc). Linked
# into libopengam and gamUnittests. Not installed and not part of the
# public C ABI.

add_library(tpc STATIC
    gam_tpc.cpp
)

set_target_properties(tpc PROPERTIES
    OUTPUT_NAME tpc
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(tpc
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so tpc can be linked into it.
target_compile_options(tpc PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_link_libraries(tpc PUBLIC sm util)
target_include_directories(tpc PRIVATE
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/util/settings>
)
