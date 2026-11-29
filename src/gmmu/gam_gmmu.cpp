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
    : m_pTableMemory(nullptr)
    , m_pAddressSpaces{}
{
}

// =====================================================================================================================
Gmmu::~Gmmu()
{
    destroyAddressSpaces();
    destroyTableMemory();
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

    result = pGmmu->createTableMemory();
    if (result != GAM_SUCCESS)
    {
        delete pGmmu;
        GAM_LOG_ERROR("failed to create gmmu, result=%d", result);
        return result;
    }

    result = pGmmu->createAddressSpaces();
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
GAMresult Gmmu::createTableMemory()
{
    GAMresult result = GAM_SUCCESS;

    TableMemory* pTableMemory = nullptr;
    result                    = TableMemory::create(&pTableMemory);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create table memory, result=%d", result);
        return result;
    }

    m_pTableMemory = pTableMemory;
    return result;
}

// =====================================================================================================================
GAMresult Gmmu::createAddressSpaces()
{
    GAMresult result = GAM_SUCCESS;

    for (int asid = 0; asid < kAsidCount; ++asid)
    {
        AddressSpace* pAddressSpace = nullptr;
        result                      = AddressSpace::create(&pAddressSpace);
        if (result != GAM_SUCCESS)
        {
            destroyAddressSpaces();
            GAM_LOG_ERROR("failed to create address spaces, result=%d", result);
            return result;
        }

        m_pAddressSpaces[asid] = pAddressSpace;
    }

    return result;
}

// =====================================================================================================================
void Gmmu::destroyAddressSpaces()
{
    for (int asid = 0; asid < kAsidCount; ++asid)
    {
        delete m_pAddressSpaces[asid];
        m_pAddressSpaces[asid] = nullptr;
    }
}

// =====================================================================================================================
void Gmmu::destroyTableMemory()
{
    if (m_pTableMemory == nullptr)
    {
        return;
    }

    delete m_pTableMemory;
    m_pTableMemory = nullptr;
}

// =====================================================================================================================
const AddressSpace* Gmmu::getAddressSpace(int asid) const
{
    if ((asid < 0) || (asid >= kAsidCount))
    {
        return nullptr;
    }

    return m_pAddressSpaces[asid];
}

// =====================================================================================================================
AddressSpace* Gmmu::getAddressSpace(int asid)
{
    return const_cast<AddressSpace*>(static_cast<const Gmmu*>(this)->getAddressSpace(asid));
}

// =====================================================================================================================
GAMresult Gmmu::setPageTableRoot(int asid, std::uint64_t rootPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    AddressSpace* pAddressSpace = getAddressSpace(asid);
    if (pAddressSpace == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set page table root, result=%d", result);
        return result;
    }

    result = pAddressSpace->setPageTableRoot(rootPhysAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to set page table root, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gmmu::translate(int asid, std::uint64_t va, std::uint64_t* pPhysAddr) const
{
    GAMresult result = GAM_SUCCESS;

    const AddressSpace* pAddressSpace = getAddressSpace(asid);
    if ((pPhysAddr == nullptr) || (pAddressSpace == nullptr) || (!isVirtualAddressInRange(va)) ||
        (!pAddressSpace->hasPageTableRoot()) || (m_pTableMemory == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
        return result;
    }

    std::uint64_t tablePhysAddr = pAddressSpace->pageTableRoot();
    for (int level = 0; level < kPageTableLevelCount; ++level)
    {
        const std::uint64_t entryPhysAddr =
            tablePhysAddr + (static_cast<std::uint64_t>(pageTableIndex(va, level)) * kPageTableEntrySize);
        std::uint64_t entry = 0;
        result              = m_pTableMemory->readEntry(entryPhysAddr, &entry);
        if ((result != GAM_SUCCESS) || (!pageTableEntryIsValid(entry)))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
            return result;
        }

        tablePhysAddr = pageTableEntryAddress(entry);
    }

    *pPhysAddr = tablePhysAddr + (va & (kPageSize - 1U));
    return result;
}

// =====================================================================================================================
GAMresult Gmmu::allocateTablePage(std::uint64_t* pPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    if (m_pTableMemory == nullptr)
    {
        result = GAM_ERROR_UNKNOWN;
        GAM_LOG_ERROR("failed to allocate table page, result=%d", result);
        return result;
    }

    result = m_pTableMemory->allocatePage(pPhysAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to allocate table page, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gmmu::writeTableEntry(std::uint64_t physAddr, std::uint64_t entry)
{
    GAMresult result = GAM_SUCCESS;

    if (m_pTableMemory == nullptr)
    {
        result = GAM_ERROR_UNKNOWN;
        GAM_LOG_ERROR("failed to write table entry, result=%d", result);
        return result;
    }

    result = m_pTableMemory->writeEntry(physAddr, entry);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write table entry, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gmmu::readTableEntry(std::uint64_t physAddr, std::uint64_t* pEntry) const
{
    GAMresult result = GAM_SUCCESS;

    if (m_pTableMemory == nullptr)
    {
        result = GAM_ERROR_UNKNOWN;
        GAM_LOG_ERROR("failed to read table entry, result=%d", result);
        return result;
    }

    result = m_pTableMemory->readEntry(physAddr, pEntry);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read table entry, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
void Gmmu::reset()
{
    for (int asid = 0; asid < kAsidCount; ++asid)
    {
        if (m_pAddressSpaces[asid] != nullptr)
        {
            m_pAddressSpaces[asid]->reset();
        }
    }

    if (m_pTableMemory != nullptr)
    {
        m_pTableMemory->reset();
    }
}

} // namespace gmmu
} // namespace gam
