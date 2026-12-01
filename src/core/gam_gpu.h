/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_gpu.h
 * @brief Internal representation of one physical software GPU.
 *
 * A `gam::core::Gpu` is a physical GPU and corresponds to a single PCIe function. It stores a stable ordinal, an
 * issued public handle, and a minimal PCI identity. It owns a uniform GPC, TPC, and SM tree, one device-memory
 * object, one GMMU with 16 address spaces, and one command processor. It does not model BAR MMIO or execute work.
 * Boundary methods may be called concurrently from multiple threads. The caller must guarantee that no call is in
 * flight on this GPU during reset or destruction.
 *
 * @todo Model BAR MMIO and execute work when those capabilities are part of the GPU representation.
 */

#ifndef OPENGAM_CORE_GAM_GPU_H
#define OPENGAM_CORE_GAM_GPU_H

#include "gam_cmd_processor.h"
#include "gam_device_memory.h"
#include "gam_gmmu.h"
#include "gam_gpc.h"

#include <opengam.h>

#include <cstddef>
#include <cstdint>
#include <pthread.h>

namespace gam
{
namespace core
{

// Number of per-page physical addresses that a virtual access keeps on the stack before it allocates.
inline constexpr std::uint64_t kInlineTranslatedPageCount = 16;

// OpenGAM software/model PCI identifiers, not a PCI-SIG assigned vendor ID.
inline constexpr std::uint16_t kSoftwarePciVendorId  = 0x0824;
inline constexpr std::uint16_t kSoftwarePciDeviceId  = 0x1978;
inline constexpr std::uint32_t kSoftwarePciClassCode = 0x030200;

class Gpu
{
public:
    // Construct a software GPU with a stable ordinal, an issued handle, and the given PCI identity fields.
    Gpu(int ordinal, GAMgpu handle, std::uint16_t pciVendorId, std::uint16_t pciDeviceId, std::uint32_t pciClassCode);

    // Destroy the command processor, the GMMU, the device memory, and the GPC, TPC, and SM tree owned by this GPU.
    ~Gpu();

    // Not copyable.
    Gpu(const Gpu&) = delete;

    // Not assignable.
    Gpu& operator=(const Gpu&) = delete;

    // Return the stable ordinal assigned when the GPU was registered.
    int ordinal() const;

    // Return the issued public handle for this GPU.
    GAMgpu handle() const;

    // Return the PCI vendor identifier stored for this GPU.
    std::uint16_t pciVendorId() const;

    // Return the PCI device identifier stored for this GPU.
    std::uint16_t pciDeviceId() const;

    // Return the PCI class code stored for this GPU.
    std::uint32_t pciClassCode() const;

    // Build a uniform GPC, TPC, and SM tree from the given counts.
    GAMresult createTopology(int gpcCount, int tpcCountPerGpc, int smCountPerTpc);

    // Return the number of GPCs owned by this GPU.
    int gpcCount() const;

    // Return the GPC at index in the range 0 .. gpcCount()-1, or null.
    const gpc::Gpc* getGpc(int index) const;

    // Return the mutable GPC at index in the range 0 .. gpcCount()-1, or null.
    gpc::Gpc* getGpc(int index);

    // Return the total number of SMs in the tree, gpcCount * tpcCountPerGpc * smCountPerTpc.
    int smCount() const;

    // Create the device memory of the given size in bytes. On failure, leave this GPU with no device memory.
    GAMresult createDeviceMemory(std::uint64_t size);

    // Return the device memory owned by this GPU, or null if none has been created.
    const memory::DeviceMemory* getDeviceMemory() const;

    // Return the mutable device memory owned by this GPU, or null if none has been created.
    memory::DeviceMemory* getDeviceMemory();

    // Create the GMMU bound to this GPU's device memory, with 16 address spaces. On failure, leave this GPU with no
    // GMMU.
    GAMresult createGmmu();

    // Return the GMMU owned by this GPU, or null if none has been created.
    const gmmu::Gmmu* getGmmu() const;

    // Return the mutable GMMU owned by this GPU, or null if none has been created.
    gmmu::Gmmu* getGmmu();

    // Create the command processor bound to this GPU's GMMU. On failure, leave this GPU with no command processor.
    GAMresult createCmdProcessor();

    // Return the command processor owned by this GPU, or null if none has been created.
    const cp::CmdProcessor* getCmdProcessor() const;

    // Return the mutable command processor owned by this GPU, or null if none has been created.
    cp::CmdProcessor* getCmdProcessor();

    // Write the value of attribute into *pValue. Takes m_mutex once.
    GAMresult getAttribute(GAMgpuAttribute attribute, std::uint64_t* pValue) const;

    // Copy size bytes from physical address physAddr into pDst. Takes m_mutex once.
    GAMresult readPhysicalMemory(std::uint64_t physAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into physical address physAddr. Takes m_mutex once.
    GAMresult writePhysicalMemory(std::uint64_t physAddr, const void* pSrc, std::size_t size);

    // Copy size bytes from virtual address virtAddr in address space asid into pDst. Every page is translated before
    // any byte is copied. Takes m_mutex once.
    GAMresult readMemory(int asid, std::uint64_t virtAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into virtual address virtAddr in address space asid. Every page is translated before
    // any byte is written. Takes m_mutex once.
    GAMresult writeMemory(int asid, std::uint64_t virtAddr, const void* pSrc, std::size_t size);

    // Program the page-table root of address space asid and invalidate its TLB entries. Takes m_mutex once.
    GAMresult setPageTableRoot(int asid, std::uint64_t rootPhysAddr);

    // Translate virtAddr in address space asid and write the physical address to *pPhysAddr. Takes m_mutex once.
    GAMresult translate(int asid, std::uint64_t virtAddr, std::uint64_t* pPhysAddr) const;

    // Invalidate every TLB entry of address space asid. Takes m_mutex once.
    GAMresult invalidateAsid(int asid);

    // Invalidate the TLB entry of the page that contains virtAddr in address space asid. Takes m_mutex once.
    GAMresult invalidatePage(int asid, std::uint64_t virtAddr);

    // Reset the command processor, GMMU translation state, and device memory, then walk owned GPCs. The object,
    // handle, topology, device memory, command processor, and GMMU remain valid. Takes m_mutex once.
    void reset();

private:
    // Destroy owned GPCs and release the GPC array.
    void destroyTopology();

    // Destroy the owned device memory.
    void destroyDeviceMemory();

    // Destroy the owned GMMU.
    void destroyGmmu();

    // Destroy the owned command processor.
    void destroyCmdProcessor();

    // Write the value of attribute into *pValue. Caller holds m_mutex.
    GAMresult getAttributeLocked(GAMgpuAttribute attribute, std::uint64_t* pValue) const;

    // Copy size bytes from physical address physAddr into pDst. Caller holds m_mutex.
    GAMresult readPhysicalMemoryLocked(std::uint64_t physAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into physical address physAddr. Caller holds m_mutex.
    GAMresult writePhysicalMemoryLocked(std::uint64_t physAddr, const void* pSrc, std::size_t size);

    // Translate every page of [virtAddr, virtAddr + size) in address space asid and write the physical address of each
    // page's part of the range to pPhysAddrs[0 .. pageCount-1]. Return GAM_ERROR_NOT_MAPPED when a page does not
    // translate or a translated part lies outside device memory. Caller holds m_mutex.
    GAMresult translateRangeLocked(int            asid,
                                   std::uint64_t  virtAddr,
                                   std::size_t    size,
                                   std::uint64_t* pPhysAddrs,
                                   std::uint64_t  pageCount) const;

    // Copy size bytes from virtual address virtAddr in address space asid into pDst. Caller holds m_mutex.
    GAMresult readMemoryLocked(int asid, std::uint64_t virtAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into virtual address virtAddr in address space asid. Caller holds m_mutex.
    GAMresult writeMemoryLocked(int asid, std::uint64_t virtAddr, const void* pSrc, std::size_t size);

    // Program the page-table root of address space asid and invalidate its TLB entries. Caller holds m_mutex.
    GAMresult setPageTableRootLocked(int asid, std::uint64_t rootPhysAddr);

    // Translate virtAddr in address space asid and write the physical address to *pPhysAddr. Caller holds m_mutex.
    GAMresult translateLocked(int asid, std::uint64_t virtAddr, std::uint64_t* pPhysAddr) const;

    // Invalidate every TLB entry of address space asid. Caller holds m_mutex.
    GAMresult invalidateAsidLocked(int asid);

    // Invalidate the TLB entry of the page that contains virtAddr in address space asid. Caller holds m_mutex.
    GAMresult invalidatePageLocked(int asid, std::uint64_t virtAddr);

    // Reset owned components. Caller holds m_mutex.
    void resetLocked();

    // Serializes every boundary call on this GPU. Not recursive. Initialized in the constructor.
    mutable pthread_mutex_t m_mutex;

    // Stable ordinal assigned by the registry for the lifetime of this GPU.
    int m_ordinal;

    // Issued public handle, unique for the process lifetime of this registration.
    GAMgpu m_handle;

    // PCI vendor identifier for this software GPU.
    std::uint16_t m_pciVendorId;

    // PCI device identifier for this software GPU.
    std::uint16_t m_pciDeviceId;

    // PCI class code for this software GPU.
    std::uint32_t m_pciClassCode;

    // Number of GPCs currently owned by this GPU.
    int m_gpcCount;

    // TPC count configured for every GPC in this tree.
    int m_tpcCountPerGpc;

    // SM count configured for every TPC in this tree.
    int m_smCountPerTpc;

    // Owned GPC pointers, or null when this GPU has no GPC array.
    gpc::Gpc** m_pGpcs;

    // Owned device memory, or null when this GPU has no device memory.
    memory::DeviceMemory* m_pDeviceMemory;

    // Owned GMMU, or null when this GPU has no GMMU.
    gmmu::Gmmu* m_pGmmu;

    // Owned command processor, or null when this GPU has no command processor.
    cp::CmdProcessor* m_pCmdProcessor;
};

} // namespace core
} // namespace gam

#endif /* OPENGAM_CORE_GAM_GPU_H */
