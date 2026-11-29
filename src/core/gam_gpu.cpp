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
Gpu::Gpu(int ordinal, std::uint16_t pciVendorId, std::uint16_t pciDeviceId, std::uint32_t pciClassCode)
    : m_ordinal(ordinal)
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

} // namespace core
} // namespace gam
