/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_test_instance_block.h
 * @brief Test-only helpers that write instance blocks and bind BAR windows through the public C ABI.
 *
 * `GamTestInstanceBlock` writes the page directory base words (at bytes 0x200 and 0x204) of an instance block with
 * ::gamGpuWritePhysicalMemory, encoded with the internal format in `gam_instance_block.h`, and commits BAR bindings
 * with
 * ::gamGpuWriteRegister in the documented low-then-high order. This type is linked only into `gamUnittests`.
 */

#ifndef OPENGAM_TESTS_HELPER_GAM_TEST_INSTANCE_BLOCK_H
#define OPENGAM_TESTS_HELPER_GAM_TEST_INSTANCE_BLOCK_H

#include <opengam.h>

#include <cstdint>

namespace tests
{
namespace helper
{

class GamTestInstanceBlock
{
public:
    // Return the GAM_INST_PAGE_DIRECTORY_BASE_LO word for pageDirectoryBase with the given aperture and
    // USE_VER2_PT_FORMAT value.
    static std::uint32_t makePageDirectoryBaseLo(std::uint64_t pageDirectoryBase,
                                                 std::uint32_t aperture,
                                                 std::uint32_t usesVer2PtFormat);

    // Return the GAM_INST_PAGE_DIRECTORY_BASE_HI word for pageDirectoryBase.
    static std::uint32_t makePageDirectoryBaseHi(std::uint64_t pageDirectoryBase);

    // Return a BAR bind low word for mode, target, and the instance block at instBlockPhysAddr.
    static std::uint32_t makeBindLo(std::uint32_t mode, std::uint32_t target, std::uint64_t instBlockPhysAddr);

    // Return the BAR1 bind high word for the instance block at instBlockPhysAddr.
    static std::uint32_t makeBindHi(std::uint64_t instBlockPhysAddr);

    // Return the BAR2 bind high word for the instance block at instBlockPhysAddr (20-bit PTR).
    static std::uint32_t makeBar2BindHi(std::uint64_t instBlockPhysAddr);

    // Write pageDirectoryBaseLo and pageDirectoryBaseHi to the page directory base words of the instance block at
    // instBlockPhysAddr on gpu.
    static GAMresult writeWords(GAMgpu        gpu,
                                std::uint64_t instBlockPhysAddr,
                                std::uint32_t pageDirectoryBaseLo,
                                std::uint32_t pageDirectoryBaseHi);

    // Write a valid device-memory page directory base pageDirectoryBase, with USE_VER2_PT_FORMAT set, to the instance
    // block at instBlockPhysAddr on gpu.
    static GAMresult write(GAMgpu gpu, std::uint64_t instBlockPhysAddr, std::uint64_t pageDirectoryBase);

    // Commit a virtual-mode binding of bar on gpu to the device-memory instance block at instBlockPhysAddr.
    static GAMresult bindVirtual(GAMgpu gpu, GAMbar bar, std::uint64_t instBlockPhysAddr);

    // Commit a virtual-mode BAR1 binding of gpu to the device-memory instance block at instBlockPhysAddr.
    static GAMresult bindVirtual(GAMgpu gpu, std::uint64_t instBlockPhysAddr);

    // Commit a physical-mode binding of bar on gpu with a device-memory TARGET.
    static GAMresult bindPhysical(GAMgpu gpu, GAMbar bar);

    // Commit a physical-mode BAR1 binding of gpu with a device-memory TARGET.
    static GAMresult bindPhysical(GAMgpu gpu);
};

} // namespace helper
} // namespace tests

#endif /* OPENGAM_TESTS_HELPER_GAM_TEST_INSTANCE_BLOCK_H */
