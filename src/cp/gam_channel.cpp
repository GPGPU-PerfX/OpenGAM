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
    , m_pending(false)
{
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
bool Channel::isPending() const
{
    return m_pending;
}

// =====================================================================================================================
void Channel::bind(std::uint64_t instBlockPhysAddr)
{
    GAM_ASSERT(gmmu::isPageAligned(instBlockPhysAddr));
    m_bound             = true;
    m_instBlockPhysAddr = instBlockPhysAddr;
}

// =====================================================================================================================
void Channel::unbind()
{
    m_bound             = false;
    m_instBlockPhysAddr = 0;
}

// =====================================================================================================================
void Channel::setPending()
{
    m_pending = true;
}

// =====================================================================================================================
void Channel::reset()
{
    unbind();
    m_pending = false;
}

} // namespace cp
} // namespace gam
