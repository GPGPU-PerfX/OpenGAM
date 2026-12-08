# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal process-level core types. Linked into libopengam and
# gamUnittests. Not installed and not part of the public C ABI.

add_library(core STATIC
    gam_global_manager.cpp
    gam_gpu.cpp
    gam_gpu_registry.cpp
    ../fabric/gam_pci_fabric.cpp
)

set_target_properties(core PROPERTIES
    OUTPUT_NAME core
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/fabric>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so core can be linked into it.
target_compile_options(core PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_link_libraries(core PUBLIC settings memory gpc gmmu cp bar mmio fabric)
