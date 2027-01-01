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

# GoogleTest is the official v1.17.0 source archive at
# third_party/googletest-1.17.0.tar.gz. Extract it into generated/ in the
# source tree and compile it in the CMake build directory. Do not install
# it with the library. Use cmake -E tar for portability; only extract
# when missing or the archive changed.
set(GTEST_ARCHIVE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/googletest-1.17.0.tar.gz")
set(GTEST_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/generated/googletest-1.17.0")
set(GTEST_SOURCE_DIR "${GTEST_ROOT}/googletest")
set(GTEST_STAMP "${GTEST_ROOT}/.extract_stamp")

if(NOT EXISTS "${GTEST_ARCHIVE}")
    message(FATAL_ERROR "GoogleTest archive not found: ${GTEST_ARCHIVE}")
endif()

set(GTEST_NEED_EXTRACT FALSE)
if(NOT EXISTS "${GTEST_SOURCE_DIR}/CMakeLists.txt")
    set(GTEST_NEED_EXTRACT TRUE)
elseif(EXISTS "${GTEST_STAMP}" AND EXISTS "${GTEST_ARCHIVE}")
    file(TIMESTAMP "${GTEST_ARCHIVE}" GTEST_ARCHIVE_TS)
    file(TIMESTAMP "${GTEST_STAMP}" GTEST_STAMP_TS)
    if(GTEST_ARCHIVE_TS STRGREATER GTEST_STAMP_TS)
        set(GTEST_NEED_EXTRACT TRUE)
    endif()
endif()

if(GTEST_NEED_EXTRACT)
    if(EXISTS "${GTEST_ROOT}")
        file(REMOVE_RECURSE "${GTEST_ROOT}")
    endif()
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/generated")
    message(STATUS "Extracting googletest into generated/ (portable: cmake -E tar)...")
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E tar xzf "${GTEST_ARCHIVE}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/generated"
        RESULT_VARIABLE TAR_RESULT
    )
    if(TAR_RESULT)
        message(FATAL_ERROR "Failed to extract googletest (result=${TAR_RESULT})")
    endif()
    file(TIMESTAMP "${GTEST_ARCHIVE}" GTEST_ARCHIVE_TS)
    file(WRITE "${GTEST_STAMP}" "${GTEST_ARCHIVE_TS}\n")
endif()

set(INSTALL_GTEST OFF CACHE BOOL "Do not install GoogleTest" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "Do not build GoogleMock" FORCE)

add_subdirectory("${GTEST_ROOT}" "${CMAKE_BINARY_DIR}/googletest" EXCLUDE_FROM_ALL)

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
