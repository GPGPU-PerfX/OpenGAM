/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_context.h"

#include "gam_gmmu.h"
#include "gam_log.h"

#include <new>

namespace gam
{
namespace cp
{

// =====================================================================================================================
Context::Context(int asid, gmmu::AddressSpace* pAddressSpace)
    : m_asid(asid)
    , m_pAddressSpace(pAddressSpace)
    , m_channelCount(0)
{
}

// =====================================================================================================================
Context::~Context() {}

// =====================================================================================================================
GAMresult Context::create(Context** ppContext, int asid, gmmu::AddressSpace* pAddressSpace)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppContext == nullptr) || (pAddressSpace == nullptr) || (asid < 0) || (asid >= gmmu::kAsidCount))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create context, result=%d", result);
        return result;
    }

    Context* pContext = new (std::nothrow) Context(asid, pAddressSpace);
    if (pContext == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create context, result=%d", result);
        return result;
    }

    *ppContext = pContext;
    return result;
}

// =====================================================================================================================
int Context::getAsid() const
{
    return m_asid;
}

// =====================================================================================================================
const gmmu::AddressSpace* Context::getAddressSpace() const
{
    return m_pAddressSpace;
}

// =====================================================================================================================
gmmu::AddressSpace* Context::getAddressSpace()
{
    return const_cast<gmmu::AddressSpace*>(static_cast<const Context*>(this)->getAddressSpace());
}

// =====================================================================================================================
int Context::channelCount() const
{
    return m_channelCount;
}

// =====================================================================================================================
void Context::incrementChannelCount()
{
    ++m_channelCount;
}

// =====================================================================================================================
void Context::decrementChannelCount()
{
    if (m_channelCount > 0)
    {
        --m_channelCount;
    }
}

} // namespace cp
} // namespace gam
