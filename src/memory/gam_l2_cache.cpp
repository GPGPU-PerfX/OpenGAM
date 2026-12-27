/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_l2_cache.h"

#include "gam_assert.h"
#include "gam_log.h"
#include "gam_physical_memory.h"

#include <cstring>
#include <new>

namespace gam
{
namespace memory
{

// =====================================================================================================================
L2Cache::L2Cache(PhysicalMemory* pPhysicalMemory)
    : m_pPhysicalMemory(pPhysicalMemory)
    , m_fetchGranularity(L2CacheFetchGranularity::Bytes64)
    , m_lines()
{
    GAM_ASSERT(pPhysicalMemory != nullptr);
}

// =====================================================================================================================
L2Cache::~L2Cache()
{
    m_lines.clear();
    m_pPhysicalMemory = nullptr;
}

// =====================================================================================================================
GAMresult L2Cache::create(L2Cache** ppL2Cache, PhysicalMemory* pPhysicalMemory)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppL2Cache == nullptr) || (pPhysicalMemory == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create l2, result=%d", result);
        return result;
    }

    L2Cache* pL2Cache = new (std::nothrow) L2Cache(pPhysicalMemory);
    if (pL2Cache == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create l2, result=%d", result);
        return result;
    }

    *ppL2Cache = pL2Cache;
    return result;
}

// =====================================================================================================================
L2CacheFetchGranularity L2Cache::getFetchGranularity() const
{
    return m_fetchGranularity;
}

// =====================================================================================================================
GAMresult L2Cache::setFetchGranularity(L2CacheFetchGranularity granularity)
{
    GAMresult result = GAM_SUCCESS;

    if ((granularity != L2CacheFetchGranularity::Bytes32) && (granularity != L2CacheFetchGranularity::Bytes64) &&
        (granularity != L2CacheFetchGranularity::Bytes128))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set l2 fetch granularity, result=%d", result);
        return result;
    }

    m_fetchGranularity = granularity;
    return result;
}

// =====================================================================================================================
L2Cache::LineApertureClass L2Cache::getApertureClass(Aperture aperture)
{
    if (aperture == Aperture::DeviceMemory)
    {
        return LineApertureClass::DeviceMemory;
    }
    else if (isSystemMemoryAperture(aperture))
    {
        return LineApertureClass::SystemMemory;
    }
    else if (isPeerAperture(aperture))
    {
        return LineApertureClass::PeerMemory;
    }
    // Aperture is internal, so any other value breaks an internal invariant. Debug builds stop here. Release builds
    // keep the previous result instead of inventing a new class.
    GAM_ASSERT(false);
    return LineApertureClass::PeerMemory;
}

// =====================================================================================================================
std::uint64_t L2Cache::getLineBase(std::uint64_t physAddr)
{
    return physAddr & ~(kLineSize - 1U);
}

// =====================================================================================================================
int L2Cache::getSectorIndex(std::uint64_t physAddr)
{
    return static_cast<int>((physAddr & (kLineSize - 1U)) / kSectorSize);
}

// =====================================================================================================================
std::uint64_t L2Cache::getSectorOffset(int sectorIndex)
{
    return static_cast<std::uint64_t>(sectorIndex) * kSectorSize;
}

// =====================================================================================================================
void L2Cache::appendFetchSectors(int sectorIndex, std::vector<int>* pSectorIndices) const
{
    GAM_ASSERT(pSectorIndices != nullptr);
    GAM_ASSERT((sectorIndex >= 0) && (sectorIndex < kSectorsPerLine));

    auto addUnique = [pSectorIndices](int index) {
        for (int existing : *pSectorIndices)
        {
            if (existing == index)
            {
                return;
            }
        }
        pSectorIndices->push_back(index);
    };

    if (m_fetchGranularity == L2CacheFetchGranularity::Bytes32)
    {
        addUnique(sectorIndex);
    }
    else if (m_fetchGranularity == L2CacheFetchGranularity::Bytes64)
    {
        addUnique(sectorIndex);
        addUnique(sectorIndex ^ 1);
    }
    else
    {
        for (int index = 0; index < kSectorsPerLine; ++index)
        {
            addUnique(index);
        }
    }
}

// =====================================================================================================================
GAMresult L2Cache::fillSector(Line* pLine, std::uint64_t lineBase, int sectorIndex)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pLine != nullptr);
    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    GAM_ASSERT((sectorIndex >= 0) && (sectorIndex < kSectorsPerLine));

    const std::uint8_t sectorBit = static_cast<std::uint8_t>(1U << sectorIndex);
    if ((pLine->validMask & sectorBit) != 0U)
    {
        return result;
    }

    const std::uint64_t sectorOffset = getSectorOffset(sectorIndex);
    result                           = m_pPhysicalMemory->readBacking(
        pLine->aperture, lineBase + sectorOffset, &pLine->data[sectorOffset], static_cast<std::size_t>(kSectorSize));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to fill l2 sector, result=%d", result);
        return result;
    }

    pLine->validMask = static_cast<std::uint8_t>(pLine->validMask | sectorBit);
    pLine->dirtyMask = static_cast<std::uint8_t>(pLine->dirtyMask & static_cast<std::uint8_t>(~sectorBit));
    return result;
}

// =====================================================================================================================
GAMresult L2Cache::writebackSector(Line* pLine, std::uint64_t lineBase, int sectorIndex)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pLine != nullptr);
    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    GAM_ASSERT((sectorIndex >= 0) && (sectorIndex < kSectorsPerLine));

    const std::uint8_t sectorBit = static_cast<std::uint8_t>(1U << sectorIndex);
    if ((pLine->dirtyMask & sectorBit) == 0U)
    {
        return result;
    }

    GAM_ASSERT((pLine->validMask & sectorBit) != 0U);

    const std::uint64_t sectorOffset = getSectorOffset(sectorIndex);
    result                           = m_pPhysicalMemory->writeBacking(
        pLine->aperture, lineBase + sectorOffset, &pLine->data[sectorOffset], static_cast<std::size_t>(kSectorSize));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write back l2 sector, result=%d", result);
        return result;
    }

    pLine->dirtyMask = static_cast<std::uint8_t>(pLine->dirtyMask & static_cast<std::uint8_t>(~sectorBit));
    return result;
}

// =====================================================================================================================
GAMresult L2Cache::prepareLineSectors(Aperture aperture, std::uint64_t physAddr, std::size_t size, Line** ppLine)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(ppLine != nullptr);
    GAM_ASSERT(size > 0U);

    const LineKey key = {getApertureClass(aperture), getLineBase(physAddr)};
    auto          it  = m_lines.find(key);
    if (it == m_lines.end())
    {
        Line line      = {};
        line.aperture  = aperture;
        line.validMask = 0;
        line.dirtyMask = 0;
        std::memset(line.data, 0, sizeof(line.data));

        auto insertResult = m_lines.emplace(key, line);
        if (!insertResult.second)
        {
            result = GAM_ERROR_OUT_OF_MEMORY;
            GAM_LOG_ERROR("failed to insert l2 line, result=%d", result);
            return result;
        }
        it = insertResult.first;
    }

    Line*               pLine = &it->second;
    std::vector<int>    fillSectors;
    const std::uint64_t rangeBegin = physAddr;
    const std::uint64_t rangeEnd   = physAddr + static_cast<std::uint64_t>(size);

    for (std::uint64_t currentAddress = rangeBegin; currentAddress < rangeEnd;)
    {
        const int           sectorIndex = getSectorIndex(currentAddress);
        const std::uint64_t sectorBase  = getLineBase(currentAddress) + getSectorOffset(sectorIndex);
        const std::uint64_t sectorEnd   = sectorBase + kSectorSize;
        const std::uint8_t  sectorBit   = static_cast<std::uint8_t>(1U << sectorIndex);

        if ((pLine->validMask & sectorBit) == 0U)
        {
            appendFetchSectors(sectorIndex, &fillSectors);
        }

        currentAddress = (sectorEnd < rangeEnd) ? sectorEnd : rangeEnd;
    }

    for (int sectorIndex : fillSectors)
    {
        result = fillSector(pLine, key.lineBase, sectorIndex);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to ensure l2 sectors valid, result=%d", result);
            return result;
        }
    }

    *ppLine = pLine;
    return result;
}

// =====================================================================================================================
GAMresult L2Cache::read(Aperture aperture, std::uint64_t physAddr, void* pDst, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);
    GAM_ASSERT(size > 0U);

    if (aperture != Aperture::DeviceMemory)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read l2, result=%d", result);
        return result;
    }

    std::uint8_t* pBytes    = static_cast<std::uint8_t*>(pDst);
    std::uint64_t addr      = physAddr;
    std::size_t   remaining = size;
    while (remaining > 0U)
    {
        const std::uint64_t lineBase   = getLineBase(addr);
        const std::uint64_t lineOffset = addr - lineBase;
        const std::uint64_t room       = kLineSize - lineOffset;
        const std::size_t   chunkSize =
            (static_cast<std::uint64_t>(remaining) < room) ? remaining : static_cast<std::size_t>(room);

        Line* pLine = nullptr;
        result      = prepareLineSectors(aperture, addr, chunkSize, &pLine);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to read l2, result=%d", result);
            return result;
        }

        GAM_ASSERT(pLine != nullptr);
        std::memcpy(pBytes, &pLine->data[lineOffset], chunkSize);

        addr += chunkSize;
        pBytes += chunkSize;
        remaining -= chunkSize;
    }

    return result;
}

// =====================================================================================================================
GAMresult L2Cache::write(Aperture aperture, std::uint64_t physAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);
    GAM_ASSERT(size > 0U);

    if (aperture != Aperture::DeviceMemory)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write l2, result=%d", result);
        return result;
    }

    const std::uint8_t* pBytes    = static_cast<const std::uint8_t*>(pSrc);
    std::uint64_t       addr      = physAddr;
    std::size_t         remaining = size;
    while (remaining > 0U)
    {
        const std::uint64_t lineBase   = getLineBase(addr);
        const std::uint64_t lineOffset = addr - lineBase;
        const std::uint64_t room       = kLineSize - lineOffset;
        const std::size_t   chunkSize =
            (static_cast<std::uint64_t>(remaining) < room) ? remaining : static_cast<std::size_t>(room);

        Line* pLine = nullptr;
        result      = prepareLineSectors(aperture, addr, chunkSize, &pLine);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write l2, result=%d", result);
            return result;
        }

        GAM_ASSERT(pLine != nullptr);
        std::memcpy(&pLine->data[lineOffset], pBytes, chunkSize);

        const std::uint64_t rangeEnd = addr + static_cast<std::uint64_t>(chunkSize);
        for (std::uint64_t currentAddress = addr; currentAddress < rangeEnd;)
        {
            const int           sectorIndex = getSectorIndex(currentAddress);
            const std::uint64_t sectorBase  = lineBase + getSectorOffset(sectorIndex);
            const std::uint64_t sectorEnd   = sectorBase + kSectorSize;
            const std::uint8_t  sectorBit   = static_cast<std::uint8_t>(1U << sectorIndex);
            pLine->dirtyMask                = static_cast<std::uint8_t>(pLine->dirtyMask | sectorBit);
            currentAddress                  = (sectorEnd < rangeEnd) ? sectorEnd : rangeEnd;
        }

        addr += chunkSize;
        pBytes += chunkSize;
        remaining -= chunkSize;
    }

    return result;
}

// =====================================================================================================================
GAMresult L2Cache::flushDirty()
{
    GAMresult result = GAM_SUCCESS;

    for (auto& entry : m_lines)
    {
        Line*               pLine    = &entry.second;
        const std::uint64_t lineBase = entry.first.lineBase;
        for (int sectorIndex = 0; sectorIndex < kSectorsPerLine; ++sectorIndex)
        {
            result = writebackSector(pLine, lineBase, sectorIndex);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to flush dirty l2 sectors, result=%d", result);
                return result;
            }
        }
    }

    return result;
}

// =====================================================================================================================
void L2Cache::invalidateSystemMemory()
{
    for (auto it = m_lines.begin(); it != m_lines.end();)
    {
        if (it->first.apertureClass == LineApertureClass::SystemMemory)
        {
            it = m_lines.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

// =====================================================================================================================
void L2Cache::invalidatePeerMemory()
{
    for (auto it = m_lines.begin(); it != m_lines.end();)
    {
        if (it->first.apertureClass == LineApertureClass::PeerMemory)
        {
            it = m_lines.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

// =====================================================================================================================
void L2Cache::waitForSystemMemoryPendingReads() {}

// =====================================================================================================================
GAMresult L2Cache::reset()
{
    GAMresult result = flushDirty();
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to reset l2, result=%d", result);
        return result;
    }

    m_lines.clear();
    return result;
}

} // namespace memory
} // namespace gam
