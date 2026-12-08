/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_aperture.h"

#include "gam_assert.h"
#include "gam_log.h"

namespace gam
{
namespace memory
{

namespace
{

// Field encodings shared by the runlist submit base, runlist channel-entry, and host-window bind apertures: 0 is
// device memory, 2 is coherent system memory, and 3 is non-coherent system memory.
constexpr std::uint32_t kFieldApertureDeviceMemory            = 0U;
constexpr std::uint32_t kFieldApertureSystemMemoryCoherent    = 2U;
constexpr std::uint32_t kFieldApertureSystemMemoryNoncoherent = 3U;

// Runlist channel-entry instance-block aperture value that hardware treats as device memory.
constexpr std::uint32_t kFieldApertureDeviceMemoryAlias = 1U;

// Instance-block page-directory aperture value that unbinds the instance block.
constexpr std::uint32_t kFieldPageDirectoryApertureInvalid = 1U;

// Invalidate-PDB aperture bit values: 0 is device memory and 1 is system memory.
constexpr std::uint32_t kFieldInvalidatePdbDeviceMemory = 0U;
constexpr std::uint32_t kFieldInvalidatePdbSystemMemory = 1U;

// =====================================================================================================================
GAMresult decodeSystemMemoryCapableAperture(std::uint32_t fieldValue, Aperture* pAperture, const char* pWhat)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pAperture != nullptr);
    GAM_ASSERT(pWhat != nullptr);

    if (fieldValue == kFieldApertureDeviceMemory)
    {
        *pAperture = Aperture::DeviceMemory;
    }
    else if (fieldValue == kFieldApertureSystemMemoryCoherent)
    {
        *pAperture = Aperture::SystemMemoryCoherent;
    }
    else if (fieldValue == kFieldApertureSystemMemoryNoncoherent)
    {
        *pAperture = Aperture::SystemMemoryNoncoherent;
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to decode %s aperture, result=%d", pWhat, result);
        return result;
    }

    return result;
}

} // namespace

// =====================================================================================================================
GAMresult decodeRunlistSubmitBaseAperture(std::uint32_t fieldValue, Aperture* pAperture)
{
    return decodeSystemMemoryCapableAperture(fieldValue, pAperture, "runlist submit base");
}

// =====================================================================================================================
GAMresult decodeRunlistInstanceBlockAperture(std::uint32_t fieldValue, Aperture* pAperture)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pAperture != nullptr);

    // Hardware treats field value 1 as device memory. OpenGAM accepts it the same way.
    if ((fieldValue == kFieldApertureDeviceMemory) || (fieldValue == kFieldApertureDeviceMemoryAlias))
    {
        *pAperture = Aperture::DeviceMemory;
        return result;
    }

    return decodeSystemMemoryCapableAperture(fieldValue, pAperture, "runlist instance block");
}

// =====================================================================================================================
GAMresult decodeRunlistUserdAperture(std::uint32_t fieldValue, Aperture* pAperture)
{
    return decodeSystemMemoryCapableAperture(fieldValue, pAperture, "runlist userd");
}

// =====================================================================================================================
GAMresult decodeHostWindowBindAperture(std::uint32_t fieldValue, Aperture* pAperture)
{
    return decodeSystemMemoryCapableAperture(fieldValue, pAperture, "host window bind");
}

// =====================================================================================================================
GAMresult decodeInstanceBlockPageDirectoryAperture(std::uint32_t fieldValue, Aperture* pAperture)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pAperture != nullptr);

    if (fieldValue == kFieldPageDirectoryApertureInvalid)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to decode instance block page directory aperture, result=%d", result);
        return result;
    }

    return decodeSystemMemoryCapableAperture(fieldValue, pAperture, "instance block page directory");
}

// =====================================================================================================================
GAMresult decodeInvalidatePdbAperture(std::uint32_t fieldValue, Aperture* pAperture)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pAperture != nullptr);

    if (fieldValue == kFieldInvalidatePdbDeviceMemory)
    {
        *pAperture = Aperture::DeviceMemory;
    }
    else if (fieldValue == kFieldInvalidatePdbSystemMemory)
    {
        // Coherent and non-coherent page-directory roots share one TLB identity for system memory.
        *pAperture = Aperture::SystemMemoryCoherent;
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to decode invalidate pdb aperture, result=%d", result);
        return result;
    }

    return result;
}

} // namespace memory
} // namespace gam
