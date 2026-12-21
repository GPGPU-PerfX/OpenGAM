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
    , m_tsgId(0)
    , m_runqueueSelector(0)
    , m_pending(false)
    , m_faulted(false)
    , m_unbindGeneration(0)
    , m_pbState()
    , m_acquireWait()
    , m_copyEngineMethodState()
    , m_subchannelClasses()
    , m_computeEngineMethodState()
{
    clearPushbufferDecodeState();
    clearSemaphoreAcquireWaitState();
    clearCopyEngineMethodState();
    clearSubchannelClasses();
    clearComputeEngineMethodState();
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
std::uint32_t Channel::getTsgId() const
{
    GAM_ASSERT(m_bound);
    return m_tsgId;
}

// =====================================================================================================================
std::uint32_t Channel::getRunqueueSelector() const
{
    GAM_ASSERT(m_bound);
    return m_runqueueSelector;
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
std::uint64_t Channel::getUnbindGeneration() const
{
    return m_unbindGeneration;
}

// =====================================================================================================================
const PushbufferDecodeState& Channel::getPushbufferDecodeState() const
{
    return m_pbState;
}

// =====================================================================================================================
const SemaphoreAcquireWaitState& Channel::getSemaphoreAcquireWaitState() const
{
    return m_acquireWait;
}

// =====================================================================================================================
void Channel::bind(memory::Aperture instBlockAperture,
                   std::uint64_t    instBlockPhysAddr,
                   memory::Aperture userdAperture,
                   std::uint64_t    userdPhysAddr,
                   std::uint32_t    tsgId,
                   std::uint32_t    runqueueSelector)
{
    GAM_ASSERT(gmmu::isPageAligned(instBlockPhysAddr));
    m_bound             = true;
    m_instBlockAperture = instBlockAperture;
    m_instBlockPhysAddr = instBlockPhysAddr;
    m_userdAperture     = userdAperture;
    m_userdPhysAddr     = userdPhysAddr;
    m_tsgId             = tsgId;
    m_runqueueSelector  = runqueueSelector;
}

// =====================================================================================================================
void Channel::unbind()
{
    if (m_bound)
    {
        ++m_unbindGeneration;
    }

    m_bound             = false;
    m_instBlockAperture = memory::Aperture::DeviceMemory;
    m_instBlockPhysAddr = 0;
    m_userdAperture     = memory::Aperture::DeviceMemory;
    m_userdPhysAddr     = 0;
    m_tsgId             = 0;
    m_runqueueSelector  = 0;
    m_faulted           = false;
    clearPushbufferDecodeState();
    clearSemaphoreAcquireWaitState();
    clearCopyEngineMethodState();
    clearSubchannelClasses();
    clearComputeEngineMethodState();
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
    clearSemaphoreAcquireWaitState();
}

// =====================================================================================================================
void Channel::setPushbufferDecodeState(const PushbufferDecodeState& state)
{
    m_pbState = state;
}

// =====================================================================================================================
void Channel::clearPushbufferDecodeState()
{
    m_pbState.active           = false;
    m_pbState.secondaryOp      = 0;
    m_pbState.methodDwordAddr  = 0;
    m_pbState.remainingCount   = 0;
    m_pbState.subchannel       = 0;
    m_pbState.segmentWordIndex = 0;
}

// =====================================================================================================================
void Channel::setSemaphoreAcquireWaitState(const SemaphoreAcquireWaitState& state)
{
    m_acquireWait = state;
}

// =====================================================================================================================
void Channel::clearSemaphoreAcquireWaitState()
{
    m_acquireWait.active           = false;
    m_acquireWait.operation        = 0;
    m_acquireWait.acquireSwitchTsg = false;
    m_acquireWait.virtAddr         = 0;
    m_acquireWait.payload          = 0;
    m_acquireWait.payloadSize      = 0;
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
SubchannelClass Channel::getSubchannelClass(std::uint32_t subchannelId) const
{
    GAM_ASSERT(subchannelId < kHardwareSubchannelCount);
    return m_subchannelClasses[subchannelId];
}

// =====================================================================================================================
void Channel::setSubchannelClass(std::uint32_t subchannelId, SubchannelClass subchannelClass)
{
    GAM_ASSERT(subchannelId < kHardwareSubchannelCount);
    m_subchannelClasses[subchannelId] = subchannelClass;
}

// =====================================================================================================================
void Channel::clearSubchannelClasses()
{
    for (std::uint32_t i = 0; i < kHardwareSubchannelCount; ++i)
    {
        m_subchannelClasses[i] = SubchannelClass::Unbound;
    }
}

// =====================================================================================================================
const compute::ComputeEngineMethodState& Channel::getComputeEngineMethodState() const
{
    return m_computeEngineMethodState;
}

// =====================================================================================================================
void Channel::setComputeEngineMethodState(const compute::ComputeEngineMethodState& state)
{
    m_computeEngineMethodState = state;
}

// =====================================================================================================================
void Channel::clearComputeEngineMethodState()
{
    m_computeEngineMethodState = {};
}

// =====================================================================================================================
void Channel::reset()
{
    unbind();
    m_pending = false;
}

} // namespace cp
} // namespace gam
