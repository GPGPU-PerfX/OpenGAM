/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_bar.h
 * @brief Internal BAR1 / BAR2 memory window.
 *
 * A `gam::bar::Bar` holds the committed bind state of one BAR memory window and serves inbound reads and writes by
 * BAR offset. Virtual mode translates each 4 KiB page from the page directory copied at the last successful bind
 * commit, then accesses physical memory by leaf aperture. Physical mode treats the BAR offset as a physical address
 * in the committed TARGET aperture. Virtual translations use the GMMU TLB; there is no separate BAR TLB yet. A
 * virtual write is all-or-nothing: when any page of the range is read-only, no byte is written.
 *
 * @todo Add a BAR TLB when its hardware behavior is established.
 * @todo Allow a bind that names an invalid instance block to succeed and fail later accesses, matching the
 * hardware unreachable-BAR idiom, when that path is modeled.
 */

#ifndef OPENGAM_BAR_GAM_BAR_H
#define OPENGAM_BAR_GAM_BAR_H

#include "gam_aperture.h"
#include "gam_gmmu.h"
#include "gam_physical_memory.h"

#include <opengam.h>

#include <cstddef>
#include <cstdint>

namespace gam
{
namespace bar
{

// Committed mode of one BAR memory window.
enum class Mode : std::uint32_t
{
    // The BAR offset is a physical address in the committed TARGET aperture. This is the reset state.
    Physical,

    // The BAR offset is a virtual address translated from the committed page directory.
    Virtual
};

class Bar
{
public:
    // Construct a BAR window of size bytes that reads instance blocks and page tables through pPhysicalMemory and
    // translates through pGmmu. engineId is the MMU fault engine identifier recorded on a virtual translation fault.
    // Both pointers must outlive the BAR. size must be non-zero.
    Bar(memory::PhysicalMemory* pPhysicalMemory, gmmu::Gmmu* pGmmu, std::uint64_t size, std::uint32_t engineId);

    // Not copyable.
    Bar(const Bar&) = delete;

    // Not assignable.
    Bar& operator=(const Bar&) = delete;

    // Commit a binding. modePhysical selects physical mode. target is the instance-block aperture in virtual mode and
    // the physical TARGET aperture in physical mode. instBlockPhysAddr is the instance-block address in virtual mode
    // and is ignored in physical mode. On failure no committed state changes.
    GAMresult commitBind(bool modePhysical, memory::Aperture target, std::uint64_t instBlockPhysAddr);

    // Restore physical mode with a device-memory TARGET and clear the committed page directory.
    void reset();

    // Return the committed mode.
    Mode getMode() const;

    // Return the committed page directory aperture. The BAR must be in virtual mode.
    memory::Aperture getPageDirectoryAperture() const;

    // Return the committed page directory base. The BAR must be in virtual mode.
    std::uint64_t getPageDirectoryBase() const;

    // Return the committed physical TARGET aperture. Meaningful in physical mode.
    memory::Aperture getPhysicalTarget() const;

    // Return the BAR size in bytes.
    std::uint64_t getSize() const;

    // Return the MMU fault engine identifier for this BAR window.
    std::uint32_t getEngineId() const;

    // Return the instance-block physical address from the last successful virtual-mode commit, or 0.
    std::uint64_t getInstanceBlockPhysAddr() const;

    // Copy size bytes from BAR offset into pDst.
    GAMresult read(std::uint64_t offset, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into BAR offset.
    GAMresult write(std::uint64_t offset, const void* pSrc, std::size_t size);

private:
    // Return true when [offset, offset + size) lies in [0, m_size).
    bool isRangeInBar(std::uint64_t offset, std::size_t size) const;

    // Translate every page of [offset, offset + size) from the committed page directory for an access of accessType.
    // The first page that does not translate or does not permit the access fails the whole range.
    GAMresult translateRange(std::uint64_t     offset,
                             std::size_t       size,
                             gmmu::AccessType  accessType,
                             std::uint64_t*    pPhysAddrs,
                             memory::Aperture* pLeafApertures,
                             std::uint64_t     pageCount) const;

    // Copy through the virtual-mode path.
    GAMresult readVirtual(std::uint64_t offset, void* pDst, std::size_t size) const;

    // Copy through the virtual-mode path.
    GAMresult writeVirtual(std::uint64_t offset, const void* pSrc, std::size_t size);

    // Copy through the physical-mode path.
    GAMresult readPhysical(std::uint64_t offset, void* pDst, std::size_t size) const;

    // Copy through the physical-mode path.
    GAMresult writePhysical(std::uint64_t offset, const void* pSrc, std::size_t size);

    // Non-owning pointer to the physical-memory dispatcher.
    memory::PhysicalMemory* m_pPhysicalMemory;

    // Non-owning pointer to the GMMU used for virtual-mode walks.
    gmmu::Gmmu* m_pGmmu;

    // Size in bytes of this BAR window.
    std::uint64_t m_size;

    // MMU fault engine identifier for this BAR window.
    std::uint32_t m_engineId;

    // Committed mode.
    Mode m_mode;

    // TARGET aperture used in physical mode, and the instance-block aperture used by the last virtual commit.
    memory::Aperture m_target;

    // Instance-block physical address from the last successful virtual-mode commit, or 0.
    std::uint64_t m_instanceBlockPhysAddr;

    // Page directory aperture copied from the instance block at the last successful virtual-mode commit.
    memory::Aperture m_pageDirectoryAperture;

    // Page directory base copied from the instance block at the last successful virtual-mode commit, or 0.
    std::uint64_t m_pageDirectoryBase;
};

} // namespace bar
} // namespace gam

#endif /* OPENGAM_BAR_GAM_BAR_H */
