/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_gpu.h
 * @brief Internal representation of one physical software GPU.
 *
 * A `gam::core::Gpu` is a physical GPU and corresponds to a single PCIe function. It stores a stable ordinal, an
 * issued public handle, and a minimal PCI identity. It does not model BAR MMIO or execute work.
 *
 * @todo Model BAR MMIO and execute work when those capabilities are part of the GPU representation.
 */

#ifndef OPENGAM_CORE_GAM_GPU_H
#define OPENGAM_CORE_GAM_GPU_H

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace core
{

// OpenGAM software/model PCI identifiers, not a PCI-SIG assigned vendor ID.
inline constexpr std::uint16_t kSoftwarePciVendorId  = 0x0824;
inline constexpr std::uint16_t kSoftwarePciDeviceId  = 0x1978;
inline constexpr std::uint32_t kSoftwarePciClassCode = 0x030200;

class Gpu
{
public:
    // Construct a software GPU with a stable ordinal, an issued handle, and the given PCI identity fields.
    Gpu(int ordinal, GAMgpu handle, std::uint16_t pciVendorId, std::uint16_t pciDeviceId, std::uint32_t pciClassCode);

    // Return the stable ordinal assigned when the GPU was registered.
    int ordinal() const;

    // Return the issued public handle for this GPU.
    GAMgpu handle() const;

    // Return the PCI vendor identifier stored for this GPU.
    std::uint16_t pciVendorId() const;

    // Return the PCI device identifier stored for this GPU.
    std::uint16_t pciDeviceId() const;

    // Return the PCI class code stored for this GPU.
    std::uint32_t pciClassCode() const;

    // Reset per-GPU state. The object and issued handle remain valid.
    void reset();

private:
    // Stable ordinal assigned by the registry for the lifetime of this GPU.
    int m_ordinal;

    // Issued public handle, unique for the process lifetime of this registration.
    GAMgpu m_handle;

    // PCI vendor identifier for this software GPU.
    std::uint16_t m_pciVendorId;

    // PCI device identifier for this software GPU.
    std::uint16_t m_pciDeviceId;

    // PCI class code for this software GPU.
    std::uint32_t m_pciClassCode;
};

} // namespace core
} // namespace gam

#endif /* OPENGAM_CORE_GAM_GPU_H */
