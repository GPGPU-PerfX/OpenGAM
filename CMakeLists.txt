cmake_minimum_required(VERSION 3.16)

project(OpenGAM VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

# Apply sanitizer flags to every target in this build, including
# GoogleTest, which is added below with add_subdirectory.
option(OGAM_ENABLE_SANITIZERS
    "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
if(OGAM_ENABLE_SANITIZERS)
    if(NOT (CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
            OR CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
        message(FATAL_ERROR "OGAM_ENABLE_SANITIZERS requires GCC or Clang")
    endif()
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

# Internal static libraries. Not installed and not part of the public C ABI.
add_subdirectory(src/util)
add_subdirectory(src/sm)
add_subdirectory(src/tpc)
add_subdirectory(src/gpc)
add_subdirectory(src/memory)
add_subdirectory(src/gmmu)
add_subdirectory(src/ce)
add_subdirectory(src/compute)
add_subdirectory(src/cp)
add_subdirectory(src/bar)
add_subdirectory(src/mmio)
add_subdirectory(src/fabric)
add_subdirectory(src/core)

add_library(opengam SHARED src/opengam.cpp)
add_library(OpenGAM::opengam ALIAS opengam)

set_target_properties(opengam PROPERTIES
    OUTPUT_NAME opengam
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)

target_include_directories(opengam
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_compile_definitions(opengam PRIVATE GAM_BUILD_LIBRARY)
target_compile_options(opengam PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)
target_link_libraries(opengam PRIVATE core)

# Public export lists: opengam.def is a GNU version script on Linux;
# opengam_macos.exports is the exported-symbols list on macOS.
# Linux and macOS are the only supported platforms for now.
if (APPLE)
    target_link_options(opengam PRIVATE
        "LINKER:-exported_symbols_list,${CMAKE_CURRENT_SOURCE_DIR}/opengam_macos.exports")
elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(opengam PRIVATE
        "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/opengam.def")
else()
    message(FATAL_ERROR "OpenGAM currently supports Linux and macOS only")
endif()

# GoogleTest is a git submodule at third_party/googletest. Compile it
# into the CMake build directory (build/googletest by default). Do not
# install it with the library.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/googletest/CMakeLists.txt")
    message(FATAL_ERROR
        "GoogleTest is missing from third_party/googletest. "
        "Initialize the submodule and re-run CMake:\n"
        "  git submodule update --init")
endif()

set(INSTALL_GTEST OFF CACHE BOOL "Do not install GoogleTest" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "Do not build GoogleMock" FORCE)

add_subdirectory(third_party/googletest "${CMAKE_BINARY_DIR}/googletest" EXCLUDE_FROM_ALL)

# gamUnittests is the unit-test binary. Each source file is a test
# module (a GoogleTest suite) with its own cases. The public ABI
# implementation is compiled into the test binary so process-lifetime
# state (initialization, settings, and the logger) is not duplicated
# with the shared library.
add_executable(gamUnittests
    src/opengam.cpp
    tests/helper/gam_test_instance_block.cpp
    tests/helper/gam_test_page_allocator.cpp
    tests/helper/gam_test_page_table_builder.cpp
    tests/helper/gam_test_runlist.cpp
    tests/helper/gam_test_system_memory.cpp
    tests/gam_model_get_version_test.cpp
    tests/gam_align_test.cpp
    tests/gam_log_test.cpp
    tests/gam_assert_test.cpp
    tests/gam_init_test.cpp
    tests/gam_gpu_test.cpp
    tests/gam_settings_test.cpp
    tests/gam_topology_test.cpp
    tests/gam_gmmu_test.cpp
    tests/gam_tlb_test.cpp
    tests/gam_page_table_format_test.cpp
    tests/gam_cmd_processor_test.cpp
    tests/gam_device_memory_test.cpp
    tests/gam_gpu_attribute_test.cpp
    tests/gam_phys_mem_test.cpp
    tests/gam_data_path_concurrency_test.cpp
    tests/gam_field_test.cpp
    tests/gam_register_test.cpp
    tests/gam_bar_test.cpp
    tests/gam_mmu_invalidate_test.cpp
    tests/gam_fault_buffer_test.cpp
    tests/gam_runlist_test.cpp
    tests/gam_instance_block_test.cpp
    tests/gam_gpfifo_test.cpp
    tests/gam_tsg_scheduling_test.cpp
    tests/gam_tsg_preempt_test.cpp
    tests/gam_memory_operation_test.cpp
    tests/gam_l2_cache_test.cpp
    tests/gam_copy_engine_test.cpp
    tests/gam_compute_engine_test.cpp
    tests/gam_system_memory_interface_test.cpp
    tests/gam_physical_memory_bus_test.cpp
    tests/gam_runlist_system_memory_test.cpp
    tests/gam_bar_system_memory_test.cpp
    tests/gam_pci_fabric_test.cpp
)

target_include_directories(gamUnittests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/helper
)
target_link_libraries(gamUnittests PRIVATE core GTest::gtest_main)

install(TARGETS opengam
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
    RUNTIME DESTINATION bin
)
install(FILES include/opengam.h include/opengam_typedefs.h include/opengam_registers.h DESTINATION include)
