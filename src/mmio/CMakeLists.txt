# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Internal register-space types (namespace gam::mmio). Linked into
# libopengam and gamUnittests. Not installed and not part of the public
# C ABI.

add_library(mmio STATIC
    gam_bus_bank.cpp
    gam_chip_identification_bank.cpp
    gam_function_bank.cpp
    gam_mmu_bank.cpp
    gam_register_file.cpp
    gam_runlist_bank.cpp
)

set_target_properties(mmio PROPERTIES
    OUTPUT_NAME mmio
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(mmio
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
)

# The shared library is built with exceptions and RTTI disabled.
# Keep the same language dialect here so mmio can be linked into it.
target_compile_options(mmio PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_link_libraries(mmio PUBLIC util memory gmmu cp bar)
