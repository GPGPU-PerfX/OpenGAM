/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_gpu.h"

namespace gam
{
namespace core
{

// =====================================================================================================================
Gpu::Gpu(int ordinal, GAMgpu handle, std::uint16_t pciVendorId, std::uint16_t pciDeviceId, std::uint32_t pciClassCode)
    : m_ordinal(ordinal)
    , m_handle(handle)
    , m_pciVendorId(pciVendorId)
    , m_pciDeviceId(pciDeviceId)
    , m_pciClassCode(pciClassCode)
{
}

// =====================================================================================================================
int Gpu::ordinal() const
{
    return m_ordinal;
}

// =====================================================================================================================
GAMgpu Gpu::handle() const
{
    return m_handle;
}

// =====================================================================================================================
std::uint16_t Gpu::pciVendorId() const
{
    return m_pciVendorId;
}

// =====================================================================================================================
std::uint16_t Gpu::pciDeviceId() const
{
    return m_pciDeviceId;
}

// =====================================================================================================================
std::uint32_t Gpu::pciClassCode() const
{
    return m_pciClassCode;
}

// =====================================================================================================================
void Gpu::reset()
{
    // TODO: Drain and free per-GPU work, memory, and context when the GPU model owns that state.
}

} // namespace core
} // namespace gam
