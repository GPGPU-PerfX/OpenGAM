/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_tlb.h"

#include "gam_page_table.h"

namespace gam
{
namespace gmmu
{

// =====================================================================================================================
Tlb::Tlb()
    : m_entries{}
    , m_nextWay{}
{
    for (int set = 0; set < kTlbSetCount; ++set)
    {
        m_nextWay[set] = 0;
        for (int way = 0; way < kTlbWayCount; ++way)
        {
            m_entries[set][way].valid = false;
        }
    }
}

// =====================================================================================================================
int Tlb::setIndex(std::uint64_t virtAddrPage)
{
    return static_cast<int>((virtAddrPage >> kPageShift) & (kTlbSetCount - 1));
}

// =====================================================================================================================
bool Tlb::lookup(int asid, std::uint64_t virtAddrPage, std::uint64_t* pPhysAddrPage) const
{
    const int set = setIndex(virtAddrPage);
    for (int way = 0; way < kTlbWayCount; ++way)
    {
        const TlbEntry& entry = m_entries[set][way];
        if (entry.valid && (entry.asid == asid) && (entry.virtAddrPage == virtAddrPage))
        {
            *pPhysAddrPage = entry.physAddrPage;
            return true;
        }
    }

    return false;
}

// =====================================================================================================================
void Tlb::fill(int asid, std::uint64_t virtAddrPage, std::uint64_t physAddrPage)
{
    const int set = setIndex(virtAddrPage);
    for (int way = 0; way < kTlbWayCount; ++way)
    {
        TlbEntry& entry = m_entries[set][way];
        if (entry.valid && (entry.asid == asid) && (entry.virtAddrPage == virtAddrPage))
        {
            entry.physAddrPage = physAddrPage;
            return;
        }
    }

    int fillWay = -1;
    for (int way = 0; way < kTlbWayCount; ++way)
    {
        if (!m_entries[set][way].valid)
        {
            fillWay = way;
            break;
        }
    }

    if (fillWay < 0)
    {
        fillWay = m_nextWay[set];
    }

    TlbEntry& entry    = m_entries[set][fillWay];
    entry.valid        = true;
    entry.asid         = asid;
    entry.virtAddrPage = virtAddrPage;
    entry.physAddrPage = physAddrPage;
    m_nextWay[set]     = (m_nextWay[set] + 1) % kTlbWayCount;
}

// =====================================================================================================================
void Tlb::invalidateAsid(int asid)
{
    for (int set = 0; set < kTlbSetCount; ++set)
    {
        for (int way = 0; way < kTlbWayCount; ++way)
        {
            TlbEntry& entry = m_entries[set][way];
            if (entry.valid && (entry.asid == asid))
            {
                entry.valid = false;
            }
        }
    }
}

// =====================================================================================================================
void Tlb::invalidatePage(int asid, std::uint64_t virtAddrPage)
{
    const int set = setIndex(virtAddrPage);
    for (int way = 0; way < kTlbWayCount; ++way)
    {
        TlbEntry& entry = m_entries[set][way];
        if (entry.valid && (entry.asid == asid) && (entry.virtAddrPage == virtAddrPage))
        {
            entry.valid = false;
            return;
        }
    }
}

// =====================================================================================================================
void Tlb::invalidateAllAsids()
{
    for (int set = 0; set < kTlbSetCount; ++set)
    {
        for (int way = 0; way < kTlbWayCount; ++way)
        {
            m_entries[set][way].valid = false;
        }
    }
}

} // namespace gmmu
} // namespace gam
