/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Implementation of the public OpenGAM C ABI. C++ exceptions are disabled for the library build and must not cross the
 * ABI.
 */

#include <opengam.h>

#include "gam_global_manager.h"
#include "gam_gmmu.h"
#include "gam_log.h"
#include "gam_page_table.h"

#include <cstddef>
#include <cstdint>

namespace
{

// =====================================================================================================================
// Return true if asid names one of the GMMU address-space slots.
bool isAsidInRange(int asid)
{
    return (asid >= 0) && (asid < gam::gmmu::kAsidCount);
}

// =====================================================================================================================
// Return true if [virtAddr, virtAddr + size) lies in the implemented virtual-address range. A zero size requires only
// that virtAddr is in range. The check does not compute virtAddr + size.
bool isVirtualRangeInRange(std::uint64_t virtAddr, std::size_t size)
{
    const std::uint64_t limit = gam::gmmu::kVirtualAddressMask + 1U;
    return gam::gmmu::isVirtualAddressInRange(virtAddr) && (static_cast<std::uint64_t>(size) <= (limit - virtAddr));
}

} // namespace

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamModelGetVersion(int* version)
{
    GAMresult result = GAM_SUCCESS;

    /* A null out-parameter is the only failure this call can report. */
    if (version == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get version, result=%d", result);
        return result;
    }

    /* Report the implementation version packed by GAM_MODEL_VERSION. */
    *version = GAM_MODEL_VERSION;
    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamInit(int flags)
{
    GAMresult result = GAM_SUCCESS;

    if (flags != 0)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to initialize, result=%d", result);
        return result;
    }

    result = gam::core::GlobalManager::getInstance().init();
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to initialize, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamDeinit(void)
{
    GAMresult result = GAM_SUCCESS;

    gam::core::GlobalManager::getInstance().deinit();
    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuGetCount(int* count)
{
    GAMresult result = GAM_SUCCESS;

    if (count == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get gpu count, result=%d", result);
        return result;
    }

    result = gam::core::GlobalManager::getInstance().gpuGetCount(count);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to get gpu count, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuGet(GAMgpu* gpu, int ordinal)
{
    GAMresult result = GAM_SUCCESS;

    if (gpu == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get gpu, result=%d", result);
        return result;
    }

    result = gam::core::GlobalManager::getInstance().gpuGet(gpu, ordinal);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to get gpu, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuCreate(GAMgpu* gpu, int flags)
{
    GAMresult result = GAM_SUCCESS;

    if (flags != 0)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu, result=%d", result);
        return result;
    }

    if (gpu == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu, result=%d", result);
        return result;
    }

    result = gam::core::GlobalManager::getInstance().gpuCreate(gpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuDestroy(GAMgpu gpu)
{
    GAMresult result = GAM_SUCCESS;

    result = gam::core::GlobalManager::getInstance().gpuDestroy(gpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to destroy gpu, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuReset(GAMgpu gpu)
{
    GAMresult result = GAM_SUCCESS;

    result = gam::core::GlobalManager::getInstance().gpuReset(gpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to reset gpu, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuGetAttribute(uint64_t* value, GAMgpuAttribute attribute, GAMgpu gpu)
{
    GAMresult result = GAM_SUCCESS;

    if (value == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get gpu attribute, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to get gpu attribute, result=%d", result);
        return result;
    }

    result = pGpu->getAttribute(attribute, value);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to get gpu attribute, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuReadPhysicalMemory(GAMgpu gpu, uint64_t physAddr, void* dst, size_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (dst == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read physical device memory, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read physical device memory, result=%d", result);
        return result;
    }

    result = pGpu->readPhysicalMemory(physAddr, dst, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read physical device memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuWritePhysicalMemory(GAMgpu gpu, uint64_t physAddr, const void* src, size_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (src == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write physical device memory, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write physical device memory, result=%d", result);
        return result;
    }

    result = pGpu->writePhysicalMemory(physAddr, src, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write physical device memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuReadMemory(GAMgpu gpu, int asid, uint64_t virtAddr, void* dst, size_t size)
{
    GAMresult result = GAM_SUCCESS;

    if ((dst == nullptr) || (!isAsidInRange(asid)) || (!isVirtualRangeInRange(virtAddr, size)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read virtual memory, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read virtual memory, result=%d", result);
        return result;
    }

    result = pGpu->readMemory(asid, virtAddr, dst, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read virtual memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuWriteMemory(GAMgpu gpu, int asid, uint64_t virtAddr, const void* src, size_t size)
{
    GAMresult result = GAM_SUCCESS;

    if ((src == nullptr) || (!isAsidInRange(asid)) || (!isVirtualRangeInRange(virtAddr, size)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write virtual memory, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write virtual memory, result=%d", result);
        return result;
    }

    result = pGpu->writeMemory(asid, virtAddr, src, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write virtual memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamMmuSetPageTableRoot(GAMgpu gpu, int asid, uint64_t rootPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    if ((!isAsidInRange(asid)) || (!gam::gmmu::isPageAligned(rootPhysAddr)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set page table root, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to set page table root, result=%d", result);
        return result;
    }

    result = pGpu->setPageTableRoot(asid, rootPhysAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to set page table root, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamMmuTranslate(uint64_t* physAddr, GAMgpu gpu, int asid, uint64_t virtAddr)
{
    GAMresult result = GAM_SUCCESS;

    if ((physAddr == nullptr) || (!isAsidInRange(asid)) || (!gam::gmmu::isVirtualAddressInRange(virtAddr)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
        return result;
    }

    result = pGpu->translate(asid, virtAddr, physAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamMmuInvalidateAsid(GAMgpu gpu, int asid)
{
    GAMresult result = GAM_SUCCESS;

    if (!isAsidInRange(asid))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to invalidate address space, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to invalidate address space, result=%d", result);
        return result;
    }

    result = pGpu->invalidateAsid(asid);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to invalidate address space, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamMmuInvalidatePage(GAMgpu gpu, int asid, uint64_t virtAddr)
{
    GAMresult result = GAM_SUCCESS;

    if ((!isAsidInRange(asid)) || (!gam::gmmu::isVirtualAddressInRange(virtAddr)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to invalidate page, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to invalidate page, result=%d", result);
        return result;
    }

    result = pGpu->invalidatePage(asid, virtAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to invalidate page, result=%d", result);
        return result;
    }

    return result;
}
