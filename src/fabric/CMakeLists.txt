# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# PCI fabric headers (namespace gam::fabric). Sources are compiled into libcore.a
# because the fabric routes into gam::core::Gpu. Headers are not installed.

add_library(fabric INTERFACE)

target_include_directories(fabric
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src/memory>
)
