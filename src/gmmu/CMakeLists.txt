# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal GPU Memory Management Unit types (namespace gam::gmmu). Linked
# into libopengam and gamUnittests. Not installed and not part of the
# public C ABI.

add_library(gmmu STATIC
    gam_fault_buffer.cpp
    gam_gmmu.cpp
    gam_instance_block.cpp
    gam_tlb.cpp
)

set_target_properties(gmmu PROPERTIES
    OUTPUT_NAME gmmu
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(gmmu
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/bar>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/mmio>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so gmmu can be linked into it.
target_compile_options(gmmu PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_link_libraries(gmmu PUBLIC memory)
