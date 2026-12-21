# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal compute-engine types (namespace gam::compute). Linked into
# libopengam and gamUnittests. Not installed and not part of the public
# C ABI.

add_library(compute STATIC
    gam_compute_engine.cpp
    gam_cta_distributor.cpp
)

set_target_properties(compute PROPERTIES
    OUTPUT_NAME compute
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(compute
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so compute can be linked into it.
target_compile_options(compute PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_link_libraries(compute PUBLIC gmmu sm)
