# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal physical memory types (namespace gam::memory). Linked
# into libopengam and gamUnittests. Not installed and not part of the
# public C ABI.

add_library(memory STATIC
    gam_aperture.cpp
    gam_device_memory.cpp
    gam_physical_memory.cpp
    gam_system_memory.cpp
)

set_target_properties(memory PROPERTIES
    OUTPUT_NAME memory
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(memory
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so memory can be linked into it.
target_compile_options(memory PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_link_libraries(memory PUBLIC settings)
