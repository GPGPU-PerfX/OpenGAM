/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_address_space.h"

#include "gam_log.h"

#include <new>

namespace gam
{
namespace gmmu
{

// =====================================================================================================================
AddressSpace::AddressSpace()
    : m_hasPageTableRoot(false)
    , m_pageTableRoot(0)
{
}

// =====================================================================================================================
AddressSpace::~AddressSpace() {}

// =====================================================================================================================
GAMresult AddressSpace::create(AddressSpace** ppAddressSpace)
{
    GAMresult result = GAM_SUCCESS;

    if (ppAddressSpace == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create address space, result=%d", result);
        return result;
    }

    AddressSpace* pAddressSpace = new (std::nothrow) AddressSpace();
    if (pAddressSpace == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create address space, result=%d", result);
        return result;
    }

    *ppAddressSpace = pAddressSpace;
    return result;
}

// =====================================================================================================================
GAMresult AddressSpace::setPageTableRoot(std::uint64_t rootPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    if (!isPageAligned(rootPhysAddr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set page table root, result=%d", result);
        return result;
    }

    m_pageTableRoot    = rootPhysAddr;
    m_hasPageTableRoot = true;
    return result;
}

// =====================================================================================================================
bool AddressSpace::hasPageTableRoot() const
{
    return m_hasPageTableRoot;
}

// =====================================================================================================================
std::uint64_t AddressSpace::getPageTableRoot() const
{
    return m_pageTableRoot;
}

// =====================================================================================================================
void AddressSpace::reset()
{
    m_hasPageTableRoot = false;
    m_pageTableRoot    = 0;
}

} // namespace gmmu
} // namespace gam
