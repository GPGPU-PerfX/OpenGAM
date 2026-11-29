/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_channel.h"

#include "gam_log.h"

#include <new>

namespace gam
{
namespace cp
{

// =====================================================================================================================
Channel::Channel(Context* pContext)
    : m_pContext(pContext)
{
}

// =====================================================================================================================
Channel::~Channel() {}

// =====================================================================================================================
GAMresult Channel::create(Channel** ppChannel, Context* pContext)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppChannel == nullptr) || (pContext == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create channel, result=%d", result);
        return result;
    }

    Channel* pChannel = new (std::nothrow) Channel(pContext);
    if (pChannel == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create channel, result=%d", result);
        return result;
    }

    *ppChannel = pChannel;
    return result;
}

// =====================================================================================================================
int Channel::getAsid() const
{
    if (m_pContext == nullptr)
    {
        return -1;
    }

    return m_pContext->getAsid();
}

// =====================================================================================================================
const Context* Channel::getContext() const
{
    return m_pContext;
}

// =====================================================================================================================
Context* Channel::getContext()
{
    return const_cast<Context*>(static_cast<const Channel*>(this)->getContext());
}

} // namespace cp
} // namespace gam
