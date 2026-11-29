/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_gmmu.h"

#include "gam_log.h"

#include <new>

namespace gam
{
namespace gmmu
{

// =====================================================================================================================
Gmmu::Gmmu()
    : m_pAddressSpace(nullptr)
{
}

// =====================================================================================================================
Gmmu::~Gmmu()
{
    destroyAddressSpace();
}

// =====================================================================================================================
GAMresult Gmmu::create(Gmmu** ppGmmu)
{
    GAMresult result = GAM_SUCCESS;

    if (ppGmmu == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gmmu, result=%d", result);
        return result;
    }

    Gmmu* pGmmu = new (std::nothrow) Gmmu();
    if (pGmmu == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create gmmu, result=%d", result);
        return result;
    }

    result = pGmmu->createAddressSpace();
    if (result != GAM_SUCCESS)
    {
        delete pGmmu;
        GAM_LOG_ERROR("failed to create gmmu, result=%d", result);
        return result;
    }

    *ppGmmu = pGmmu;
    return result;
}

// =====================================================================================================================
GAMresult Gmmu::createAddressSpace()
{
    GAMresult result = GAM_SUCCESS;

    AddressSpace* pAddressSpace = nullptr;
    result                      = AddressSpace::create(&pAddressSpace);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create address space, result=%d", result);
        return result;
    }

    m_pAddressSpace = pAddressSpace;
    return result;
}

// =====================================================================================================================
void Gmmu::destroyAddressSpace()
{
    if (m_pAddressSpace == nullptr)
    {
        return;
    }

    delete m_pAddressSpace;
    m_pAddressSpace = nullptr;
}

// =====================================================================================================================
const AddressSpace* Gmmu::addressSpace() const
{
    return m_pAddressSpace;
}

// =====================================================================================================================
AddressSpace* Gmmu::addressSpace()
{
    return const_cast<AddressSpace*>(static_cast<const Gmmu*>(this)->addressSpace());
}

// =====================================================================================================================
void Gmmu::reset()
{
    if (m_pAddressSpace != nullptr)
    {
        m_pAddressSpace->reset();
    }
}

} // namespace gmmu
} // namespace gam
