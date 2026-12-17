/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_fault_buffer.h
 * @brief Internal MMU fault-buffer state and entry writer.
 *
 * A `gam::gmmu::FaultBuffer` models two software-readable fault record rings. Index 0 is non-replayable and index 1
 * is replayable. The first version's producers write only index 0. Ring bases are BAR2 virtual addresses. Entries are
 * written by translating that address through BAR2's committed page directory. A failure while writing an entry does
 * not change the original translation result and does not append another fault record.
 */

#ifndef OPENGAM_GMMU_GAM_FAULT_BUFFER_H
#define OPENGAM_GMMU_GAM_FAULT_BUFFER_H

#include "gam_aperture.h"

#include <opengam.h>

#include <cstddef>
#include <cstdint>

namespace gam
{
namespace bar
{
class Bar;
} // namespace bar

namespace gmmu
{

class Gmmu;

// Kind of access that produced a fault record.
enum class FaultAccessType : std::uint32_t
{
    // A virtual read.
    VirtualRead = 0,

    // A virtual write.
    VirtualWrite = 1,
};

// Fault type stored in a fault-buffer entry.
enum class FaultType : std::uint32_t
{
    // An invalid page-table entry.
    PageTableEntry = 2,

    // A write to a read-only page.
    ReadOnlyViolation = 6,
};

// Client identity supplied with a translation that may record a fault.
struct FaultClientContext
{
    // Engine identifier written into the fault entry.
    std::uint32_t engineId;

    // Client identifier written into the fault entry.
    std::uint32_t clientId;

    // Client type written into the fault entry.
    std::uint32_t clientType;

    // Aperture of the instance block that owned the translation.
    memory::Aperture instanceAperture;

    // Physical address of the instance block that owned the translation.
    std::uint64_t instancePhysAddr;
};

class FaultBuffer
{
public:
    // Construct an empty fault buffer bound to pGmmu for BAR2 page-directory walks. pGmmu must outlive the buffer.
    explicit FaultBuffer(Gmmu* pGmmu);

    // Not copyable.
    FaultBuffer(const FaultBuffer&) = delete;

    // Not assignable.
    FaultBuffer& operator=(const FaultBuffer&) = delete;

    // Bind the BAR2 window used to translate ring virtual addresses. pBar2 may be null until the GPU creates BAR2.
    void setBar2(bar::Bar* pBar2);

    // Read the register at the bank-relative offset into *pValue.
    GAMresult readRegister(std::uint32_t offset, std::uint32_t* pValue) const;

    // Write value to the register at the bank-relative offset.
    GAMresult writeRegister(std::uint32_t offset, std::uint32_t value);

    // Append one non-replayable fault record when buffer 0 is enabled. On any recording failure log an error and leave
    // the caller's translation result unchanged. Never records a fault for a failure while writing the ring itself.
    void record(std::uint64_t             faultVirtAddr,
                FaultAccessType           accessType,
                FaultType                 faultType,
                const FaultClientContext& client);

    // Restore every register shadow and latch to reset values. Device or system memory that holds ring entries is not
    // cleared.
    void reset();

private:
    // Per-buffer control and pointer state.
    struct RingState
    {
        // Low word of the programmed BAR2 virtual base, including the address-mode bit.
        std::uint32_t baseLo;

        // High word of the programmed BAR2 virtual base.
        std::uint32_t baseHi;

        // Entry index software will consume next.
        std::uint32_t getPtr;

        // Entry index where the next record will be written.
        std::uint32_t putPtr;

        // Programmed SIZE register value, including enable and overflow-intr bits.
        std::uint32_t size;

        // Sticky overflow bit mirrored into GET and STATUS.
        bool overflow;
    };

    // Return true when offset names a fault-buffer register handled by this object.
    static bool isFaultBufferOffset(std::uint32_t offset);

    // Return the programmed entry count for ringIndex, or 0 when the SIZE.VALUE field is 0.
    std::uint32_t getEntryCount(std::uint32_t ringIndex) const;

    // Return true when SIZE.ENABLE is set for ringIndex.
    bool isEnabled(std::uint32_t ringIndex) const;

    // Return the programmed BAR2 virtual base for ringIndex.
    std::uint64_t getBaseVirtAddr(std::uint32_t ringIndex) const;

    // Return true when the ring has no free slot for a new entry under the one-slot-empty full rule.
    bool isFull(std::uint32_t ringIndex) const;

    // Encode one 32-byte entry into entryWords.
    void encodeEntry(std::uint32_t             entryWords[8],
                     std::uint64_t             faultVirtAddr,
                     FaultAccessType           accessType,
                     FaultType                 faultType,
                     const FaultClientContext& client) const;

    // Translate virtAddr through BAR2's committed page directory and write size bytes from pSrc. Does not record a
    // fault when the translation or write fails.
    GAMresult writeThroughBar2(std::uint64_t virtAddr, const void* pSrc, std::size_t size);

    // Update the last-fault snapshot registers from a recorded entry.
    void updateSnapshot(const std::uint32_t entryWords[8]);

    // Map an OpenGAM aperture to the fault-entry instance-block aperture field.
    static std::uint32_t encodeInstanceAperture(memory::Aperture aperture);

    // Non-owning GMMU used to walk BAR2's page directory when writing entries.
    Gmmu* m_pGmmu;

    // Non-owning BAR2 window that supplies the page directory for ring writes, or null before BAR2 exists.
    bar::Bar* m_pBar2;

    // Control state for the non-replayable and replayable rings.
    RingState m_rings[2];

    // Model-visible status latch.
    std::uint32_t m_status;

    // Snapshot of the faulting address, low word.
    std::uint32_t m_faultAddrLo;

    // Snapshot of the faulting address, high word.
    std::uint32_t m_faultAddrHi;

    // Snapshot of the instance-block address, low word.
    std::uint32_t m_faultInstAddrLo;

    // Snapshot of the instance-block address, high word.
    std::uint32_t m_faultInstAddrHi;

    // Snapshot of the fault info word.
    std::uint32_t m_faultInfo;
};

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_FAULT_BUFFER_H */
