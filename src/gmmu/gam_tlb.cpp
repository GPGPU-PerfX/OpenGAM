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
bool Tlb::matches(const TlbEntry&  entry,
                  memory::Aperture pdbAperture,
                  std::uint64_t    pdbPhysAddr,
                  std::uint64_t    virtAddrPage)
{
    return entry.valid && (entry.pdbAperture == pdbAperture) && (entry.pdbPhysAddr == pdbPhysAddr) &&
           (entry.virtAddrPage == virtAddrPage);
}

// =====================================================================================================================
bool Tlb::lookup(memory::Aperture  pdbAperture,
                 std::uint64_t     pdbPhysAddr,
                 std::uint64_t     virtAddrPage,
                 std::uint64_t*    pPhysAddrPage,
                 memory::Aperture* pLeafAperture,
                 PageAttributes*   pAttributes) const
{
    const int set = setIndex(virtAddrPage);
    for (int way = 0; way < kTlbWayCount; ++way)
    {
        const TlbEntry& entry = m_entries[set][way];
        if (matches(entry, pdbAperture, pdbPhysAddr, virtAddrPage))
        {
            *pPhysAddrPage = entry.physAddrPage;
            *pLeafAperture = entry.leafAperture;
            *pAttributes   = entry.attributes;
            return true;
        }
    }

    return false;
}

// =====================================================================================================================
void Tlb::fill(memory::Aperture      pdbAperture,
               std::uint64_t         pdbPhysAddr,
               std::uint64_t         virtAddrPage,
               std::uint64_t         physAddrPage,
               memory::Aperture      leafAperture,
               const PageAttributes& attributes)
{
    const int set = setIndex(virtAddrPage);
    for (int way = 0; way < kTlbWayCount; ++way)
    {
        TlbEntry& entry = m_entries[set][way];
        if (matches(entry, pdbAperture, pdbPhysAddr, virtAddrPage))
        {
            entry.physAddrPage = physAddrPage;
            entry.leafAperture = leafAperture;
            entry.attributes   = attributes;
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
    entry.pdbAperture  = pdbAperture;
    entry.pdbPhysAddr  = pdbPhysAddr;
    entry.virtAddrPage = virtAddrPage;
    entry.physAddrPage = physAddrPage;
    entry.leafAperture = leafAperture;
    entry.attributes   = attributes;
    m_nextWay[set]     = (m_nextWay[set] + 1) % kTlbWayCount;
}

// =====================================================================================================================
void Tlb::invalidatePageDirectory(memory::Aperture pdbAperture, std::uint64_t pdbPhysAddr)
{
    for (int set = 0; set < kTlbSetCount; ++set)
    {
        for (int way = 0; way < kTlbWayCount; ++way)
        {
            TlbEntry& entry = m_entries[set][way];
            if (entry.valid && (entry.pdbAperture == pdbAperture) && (entry.pdbPhysAddr == pdbPhysAddr))
            {
                entry.valid = false;
            }
        }
    }
}

// =====================================================================================================================
void Tlb::invalidatePage(memory::Aperture pdbAperture, std::uint64_t pdbPhysAddr, std::uint64_t virtAddrPage)
{
    const int set = setIndex(virtAddrPage);
    for (int way = 0; way < kTlbWayCount; ++way)
    {
        TlbEntry& entry = m_entries[set][way];
        if (matches(entry, pdbAperture, pdbPhysAddr, virtAddrPage))
        {
            entry.valid = false;
            return;
        }
    }
}

// =====================================================================================================================
void Tlb::invalidatePageRange(memory::Aperture pdbAperture,
                              std::uint64_t    pdbPhysAddr,
                              std::uint64_t    virtAddrPageBase,
                              std::uint64_t    size)
{
    for (int set = 0; set < kTlbSetCount; ++set)
    {
        for (int way = 0; way < kTlbWayCount; ++way)
        {
            TlbEntry& entry = m_entries[set][way];
            if (entry.valid && (entry.pdbAperture == pdbAperture) && (entry.pdbPhysAddr == pdbPhysAddr) &&
                ((entry.virtAddrPage - virtAddrPageBase) < size))
            {
                entry.valid = false;
            }
        }
    }
}

// =====================================================================================================================
void Tlb::invalidatePageAllPageDirectories(std::uint64_t virtAddrPage)
{
    const int set = setIndex(virtAddrPage);
    for (int way = 0; way < kTlbWayCount; ++way)
    {
        TlbEntry& entry = m_entries[set][way];
        if (entry.valid && (entry.virtAddrPage == virtAddrPage))
        {
            entry.valid = false;
        }
    }
}

// =====================================================================================================================
void Tlb::invalidateAll()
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
