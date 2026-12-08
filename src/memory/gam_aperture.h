/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_aperture.h
 * @brief Neutral physical-memory aperture values and field decoders.
 *
 * `gam::memory::Aperture` describes where a physical pointer lives. Its values are internal and are not the encodings
 * used by any register or runlist field. Each decoder maps one field encoding to an aperture or rejects it. Peer is a
 * first-class aperture so a later peer physical path can plug into the same dispatch; OpenGAM does not route peer
 * requests yet.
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
    SystemMemoryNoncoherent = 2,

    // The pointer addresses a peer GPU. OpenGAM does not implement peer routing yet.
    Peer = 3
};

// Decode a runlist submit-base aperture field (0 device memory, 2/3 system memory) into *pAperture.
GAMresult decodeRunlistSubmitBaseAperture(std::uint32_t fieldValue, Aperture* pAperture);

// Decode a runlist channel-entry instance-block aperture field. Values 0 and 1 are device memory; 2/3 are system
// memory. Value 1 is accepted as device memory to match hardware.
GAMresult decodeRunlistInstanceBlockAperture(std::uint32_t fieldValue, Aperture* pAperture);

// Decode a runlist channel-entry USERD aperture field (0 device memory, 2/3 system memory). Value 1 (link-coherent
// device memory in hardware) is rejected; it is not the PTE peer encoding.
GAMresult decodeRunlistUserdAperture(std::uint32_t fieldValue, Aperture* pAperture);

// Decode a host-window bind aperture field (0 device memory, 2/3 system memory).
GAMresult decodeHostWindowBindAperture(std::uint32_t fieldValue, Aperture* pAperture);

// Decode an instance-block page-directory aperture field (0 device memory, 1 invalid/unbind, 2/3 system memory). Peer
// is not a page-directory encoding.
GAMresult decodeInstanceBlockPageDirectoryAperture(std::uint32_t fieldValue, Aperture* pAperture);

// Decode an invalidate-PDB aperture field (0 device memory, 1 system memory). The returned aperture is a TLB
// page-directory tag: system memory uses the shared SystemMemoryCoherent tag so coherent and non-coherent roots match.
GAMresult decodeInvalidatePdbAperture(std::uint32_t fieldValue, Aperture* pAperture);

// Return true when aperture names system memory.
inline bool isSystemMemoryAperture(Aperture aperture)
{
    return (aperture == Aperture::SystemMemoryCoherent) || (aperture == Aperture::SystemMemoryNoncoherent);
}

// Return true when aperture names a peer GPU.
inline bool isPeerAperture(Aperture aperture)
{
    return aperture == Aperture::Peer;
}

// Return the TLB page-directory tag for aperture. Only the two system-memory flavors collapse together; device memory
// and peer stay distinct so a later peer identity does not need a rewrite of this helper.
inline Aperture getPageDirectoryTlbAperture(Aperture aperture)
{
    if (isSystemMemoryAperture(aperture))
    {
        return Aperture::SystemMemoryCoherent;
    }

    return aperture;
}

} // namespace memory
} // namespace gam

#endif /* OPENGAM_MEMORY_GAM_APERTURE_H */
