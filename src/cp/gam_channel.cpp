/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_channel.h"

#include "gam_assert.h"
#include "gam_page_table.h"

namespace gam
{
namespace cp
{

// =====================================================================================================================
Channel::Channel()
    : m_bound(false)
    , m_instBlockPhysAddr(0)
    , m_userdPhysAddr(0)
    , m_userdAperture(0)
    , m_pending(false)
    , m_faulted(false)
    , m_pbState()
{
    clearPushbufferDecodeState();
}

// =====================================================================================================================
bool Channel::isBound() const
{
    return m_bound;
}

// =====================================================================================================================
std::uint64_t Channel::getInstanceBlockPhysAddr() const
{
    GAM_ASSERT(m_bound);
    return m_instBlockPhysAddr;
}

// =====================================================================================================================
std::uint64_t Channel::getUserdPhysAddr() const
{
    GAM_ASSERT(m_bound);
    return m_userdPhysAddr;
}

// =====================================================================================================================
std::uint32_t Channel::getUserdAperture() const
{
    GAM_ASSERT(m_bound);
    return m_userdAperture;
}

// =====================================================================================================================
bool Channel::isPending() const
{
    return m_pending;
}

// =====================================================================================================================
bool Channel::isFaulted() const
{
    return m_faulted;
}

// =====================================================================================================================
const PushbufferDecodeState& Channel::getPushbufferDecodeState() const
{
    return m_pbState;
}

// =====================================================================================================================
void Channel::bind(std::uint64_t instBlockPhysAddr, std::uint64_t userdPhysAddr, std::uint32_t userdAperture)
{
    GAM_ASSERT(gmmu::isPageAligned(instBlockPhysAddr));
    m_bound             = true;
    m_instBlockPhysAddr = instBlockPhysAddr;
    m_userdPhysAddr     = userdPhysAddr;
    m_userdAperture     = userdAperture;
}

// =====================================================================================================================
void Channel::unbind()
{
    m_bound             = false;
    m_instBlockPhysAddr = 0;
    m_userdPhysAddr     = 0;
    m_userdAperture     = 0;
    m_faulted           = false;
    clearPushbufferDecodeState();
}

// =====================================================================================================================
void Channel::setPending()
{
    m_pending = true;
}

// =====================================================================================================================
void Channel::clearPending()
{
    m_pending = false;
}

// =====================================================================================================================
void Channel::setFaulted()
{
    m_faulted = true;
    clearPushbufferDecodeState();
}

// =====================================================================================================================
void Channel::setPushbufferDecodeState(const PushbufferDecodeState& state)
{
    m_pbState = state;
}

// =====================================================================================================================
void Channel::clearPushbufferDecodeState()
{
    m_pbState.active          = false;
    m_pbState.secondaryOp     = 0;
    m_pbState.methodDwordAddr = 0;
    m_pbState.remainingCount  = 0;
}

// =====================================================================================================================
void Channel::reset()
{
    unbind();
    m_pending = false;
}

} // namespace cp
} // namespace gam
