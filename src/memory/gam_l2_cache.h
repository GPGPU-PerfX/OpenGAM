/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_l2_cache.h
 * @brief Per-GPU functional last-level cache owned by PhysicalMemory.
 *
 * A `gam::memory::L2Cache` is a write-back line table with no capacity limit and no replacement. It caches device
 * memory only. Each line is 128 bytes and holds four 32-byte sectors. Valid and dirty state are tracked per sector. A
 * miss fills sectors according to the current fetch granularity (32, 64, or 128 bytes; default 64). Already-valid
 * sectors are not re-fetched during promotion. Flush writes back only dirty sectors. System memory never enters this
 * table: on a discrete GPU it is pinned or registered pageable host memory and stays uncached. The page-table walker
 * also bypasses L2 through PhysicalMemory backing helpers. These types are internal and are not part of the public C
 * ABI.
 */

#ifndef OPENGAM_MEMORY_GAM_L2_CACHE_H
#define OPENGAM_MEMORY_GAM_L2_CACHE_H

#include "gam_aperture.h"

#include <opengam.h>

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace gam
{
namespace memory
{

class PhysicalMemory;

// Fetch granularity in bytes for a miss fill. Values other than 32, 64, and 128 are rejected by setFetchGranularity.
enum class L2CacheFetchGranularity : std::uint32_t
{
    // Fill only the requested sector.
    Bytes32 = 32,

    // Fill the requested sector and its 64-byte-aligned companion (default).
    Bytes64 = 64,

    // Fill all four sectors of the line.
    Bytes128 = 128
};

class L2Cache
{
public:
    // Create an empty L2Cache that fills and writes back through pPhysicalMemory, and write the object to *ppL2Cache.
    static GAMresult create(L2Cache** ppL2Cache, PhysicalMemory* pPhysicalMemory);

    // Destroy the line table. Dirty lines are discarded without writeback; callers that need writeback must flush
    // first.
    ~L2Cache();

    // Not copyable.
    L2Cache(const L2Cache&) = delete;

    // Not assignable.
    L2Cache& operator=(const L2Cache&) = delete;

    // Return the current miss-fill fetch granularity in bytes.
    L2CacheFetchGranularity getFetchGranularity() const;

    // Set the miss-fill fetch granularity to granularity. Only 32, 64, and 128 are accepted.
    GAMresult setFetchGranularity(L2CacheFetchGranularity granularity);

    // Copy size bytes from device-memory physical address physAddr into pDst through the line table.
    GAMresult read(Aperture aperture, std::uint64_t physAddr, void* pDst, std::size_t size);

    // Copy size bytes from pSrc into device-memory physical address physAddr through the line table.
    GAMresult write(Aperture aperture, std::uint64_t physAddr, const void* pSrc, std::size_t size);

    // Write every dirty sector back to backing and clear its dirty bit. Valid clean sectors are left in place.
    GAMresult flushDirty();

    // Discard every system-memory line without writeback. System memory does not enter L2, so the table has none.
    void invalidateSystemMemory();

    // Discard every peer-memory line. This model never fills peer lines, so the table has none.
    void invalidatePeerMemory();

    // Wait until outstanding system-memory reads cannot be modified by a later reflected write. The model has no
    // asynchronous system-memory reads, so this is a no-op after field validation at the caller.
    void waitForSystemMemoryPendingReads();

    // Flush dirty sectors, then discard every line. The object remains valid.
    GAMresult reset();

private:
    // Sector size in bytes.
    static constexpr std::uint64_t kSectorSize = 32;

    // Line size in bytes.
    static constexpr std::uint64_t kLineSize = 128;

    // Number of sectors in one line.
    static constexpr int kSectorsPerLine = 4;

    // Aperture class stored on a line tag.
    enum class LineApertureClass : std::uint32_t
    {
        DeviceMemory = 0,
        SystemMemory = 1,
        PeerMemory   = 2
    };

    // One cached line.
    struct Line
    {
        // Aperture used for backing fills and writebacks (preserves coherent versus non-coherent).
        Aperture aperture;

        // Cached bytes for the 128-byte line.
        std::uint8_t data[kLineSize];

        // Bit i is set when sector i holds valid data.
        std::uint8_t validMask;

        // Bit i is set when sector i is dirty relative to backing.
        std::uint8_t dirtyMask;
    };

    // Key of a line in the table.
    struct LineKey
    {
        // Aperture class of the line.
        LineApertureClass apertureClass;

        // Line-aligned physical address.
        std::uint64_t lineBase;

        // Return true when this key equals other.
        bool operator==(const LineKey& other) const
        {
            return (apertureClass == other.apertureClass) && (lineBase == other.lineBase);
        }
    };

    // Hash of a line key.
    struct LineKeyHash
    {
        // Return a hash of key.
        std::size_t operator()(const LineKey& key) const
        {
            const std::uint64_t classBits = static_cast<std::uint64_t>(key.apertureClass);
            return static_cast<std::size_t>(key.lineBase ^ (classBits << 1));
        }
    };

    // Construct an empty L2Cache that uses pPhysicalMemory for backing fills and writebacks.
    explicit L2Cache(PhysicalMemory* pPhysicalMemory);

    // Return the aperture class for aperture.
    static LineApertureClass getApertureClass(Aperture aperture);

    // Return the line-aligned address of physAddr.
    static std::uint64_t getLineBase(std::uint64_t physAddr);

    // Return the sector index of physAddr within its line.
    static int getSectorIndex(std::uint64_t physAddr);

    // Return the byte offset of sectorIndex within its line.
    static std::uint64_t getSectorOffset(int sectorIndex);

    // Append the sector indices that a miss at sectorIndex must fill for the current fetch granularity into
    // *pSectorIndices, without duplicates against the values already present.
    void appendFetchSectors(int sectorIndex, std::vector<int>* pSectorIndices) const;

    // Ensure every sector needed for [physAddr, physAddr + size) is valid, filling misses by the current granularity.
    // Writes the line pointer to *ppLine.
    GAMresult prepareLineSectors(Aperture aperture, std::uint64_t physAddr, std::size_t size, Line** ppLine);

    // Fill one missing sector of *pLine at sectorIndex from backing. Already-valid sectors are left unchanged.
    GAMresult fillSector(Line* pLine, std::uint64_t lineBase, int sectorIndex);

    // Write one dirty sector of *pLine at sectorIndex back to backing and clear its dirty bit.
    GAMresult writebackSector(Line* pLine, std::uint64_t lineBase, int sectorIndex);

    // Non-owning physical memory used for backing fills and writebacks.
    PhysicalMemory* m_pPhysicalMemory;

    // Miss-fill fetch granularity.
    L2CacheFetchGranularity m_fetchGranularity;

    // Line table keyed by aperture class and line base. No capacity limit.
    std::unordered_map<LineKey, Line, LineKeyHash> m_lines;
};

} // namespace memory
} // namespace gam

#endif /* OPENGAM_MEMORY_GAM_L2_CACHE_H */
