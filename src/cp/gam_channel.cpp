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
    , m_instBlockAperture(memory::Aperture::DeviceMemory)
    , m_instBlockPhysAddr(0)
    , m_userdAperture(memory::Aperture::DeviceMemory)
    , m_userdPhysAddr(0)
    , m_pending(false)
    , m_faulted(false)
    , m_pbState()
    , m_copyEngineMethodState()
{
    clearPushbufferDecodeState();
    clearCopyEngineMethodState();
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
memory::Aperture Channel::getInstanceBlockAperture() const
{
    GAM_ASSERT(m_bound);
    return m_instBlockAperture;
}

// =====================================================================================================================
memory::Aperture Channel::getUserdAperture() const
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
void Channel::bind(memory::Aperture instBlockAperture,
                   std::uint64_t    instBlockPhysAddr,
                   memory::Aperture userdAperture,
                   std::uint64_t    userdPhysAddr)
{
    GAM_ASSERT(gmmu::isPageAligned(instBlockPhysAddr));
    m_bound             = true;
    m_instBlockAperture = instBlockAperture;
    m_instBlockPhysAddr = instBlockPhysAddr;
    m_userdAperture     = userdAperture;
    m_userdPhysAddr     = userdPhysAddr;
}

// =====================================================================================================================
void Channel::unbind()
{
    m_bound             = false;
    m_instBlockAperture = memory::Aperture::DeviceMemory;
    m_instBlockPhysAddr = 0;
    m_userdAperture     = memory::Aperture::DeviceMemory;
    m_userdPhysAddr     = 0;
    m_faulted           = false;
    clearPushbufferDecodeState();
    clearCopyEngineMethodState();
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
    m_pbState.subchannel      = 0;
}

// =====================================================================================================================
const ce::CopyEngineMethodState& Channel::getCopyEngineMethodState() const
{
    return m_copyEngineMethodState;
}

// =====================================================================================================================
void Channel::setCopyEngineMethodState(const ce::CopyEngineMethodState& state)
{
    m_copyEngineMethodState = state;
}

// =====================================================================================================================
void Channel::clearCopyEngineMethodState()
{
    m_copyEngineMethodState = {};
}

// =====================================================================================================================
void Channel::reset()
{
    unbind();
    m_pending = false;
}

} // namespace cp
} // namespace gam
