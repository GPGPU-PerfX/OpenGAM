/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_aperture.h
 * @brief Neutral physical-memory aperture values and field decoders.
 *
 * `gam::memory::Aperture` describes where a physical pointer lives. Its values are internal and are not the encodings
 * used by any register or runlist field. Each decoder maps one field encoding to an aperture or rejects it. Page-
 * directory and page-table apertures that name system memory are rejected until the page-table format stage opens them.
 */

#ifndef OPENGAM_MEMORY_GAM_APERTURE_H
#define OPENGAM_MEMORY_GAM_APERTURE_H

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace memory
{

// Where a physical pointer lives. Values are neutral and are not field encodings.
enum class Aperture : std::uint32_t
{
    // The pointer addresses device memory.
    DeviceMemory = 0,

    // The pointer addresses coherent system memory.
    SystemMemoryCoherent = 1,

    // The pointer addresses non-coherent system memory.
    SystemMemoryNoncoherent = 2
};

// Decode a runlist submit-base aperture field (0 device memory, 2/3 system memory) into *pAperture.
GAMresult decodeRunlistSubmitBaseAperture(std::uint32_t fieldValue, Aperture* pAperture);

// Decode a runlist channel-entry instance-block aperture field. Values 0 and 1 are device memory; 2/3 are system
// memory. Value 1 is accepted as device memory to match hardware.
GAMresult decodeRunlistInstanceBlockAperture(std::uint32_t fieldValue, Aperture* pAperture);

// Decode a runlist channel-entry USERD aperture field (0 device memory, 2/3 system memory). Value 1 is rejected.
GAMresult decodeRunlistUserdAperture(std::uint32_t fieldValue, Aperture* pAperture);

// Decode a host-window bind aperture field (0 device memory, 2/3 system memory).
GAMresult decodeHostWindowBindAperture(std::uint32_t fieldValue, Aperture* pAperture);

// Return true when aperture names system memory.
inline bool isSystemMemoryAperture(Aperture aperture)
{
    return (aperture == Aperture::SystemMemoryCoherent) || (aperture == Aperture::SystemMemoryNoncoherent);
}

} // namespace memory
} // namespace gam

#endif /* OPENGAM_MEMORY_GAM_APERTURE_H */
