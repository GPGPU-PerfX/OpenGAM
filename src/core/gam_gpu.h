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
 * object, one system-memory bus port, one physical-memory dispatcher, one GMMU, one command processor with its
 * channels, and one register file. Host virtual accesses go through
 * the host window: they translate from the page directory base committed in the register file's BUS bank with the
 * GMMU walk that uses no TLB. Channels are bound by runlists submitted through the register file's RUNLIST bank. It
 * does not execute work.
 * Boundary methods may be called concurrently from multiple threads. The caller must guarantee that no call is in
 * flight on this GPU during reset or destruction.
 *
 * @todo Execute work when that capability is part of the GPU representation.
 */

#ifndef OPENGAM_CORE_GAM_GPU_H
#define OPENGAM_CORE_GAM_GPU_H

#include "gam_cmd_processor.h"
#include "gam_device_memory.h"
#include "gam_gmmu.h"
#include "gam_gpc.h"
#include "gam_physical_memory.h"
#include "gam_register_file.h"
#include "gam_system_memory.h"

#include <opengam.h>

#include <cstddef>
#include <cstdint>
#include <pthread.h>

namespace gam
{
namespace core
{

// OpenGAM software/model PCI identifiers, not a PCI-SIG assigned vendor ID.
inline constexpr std::uint16_t kSoftwarePciVendorId  = 0x0824;
inline constexpr std::uint16_t kSoftwarePciDeviceId  = 0x1978;
inline constexpr std::uint32_t kSoftwarePciClassCode = 0x030200;

// OpenGAM software/model chip identity reported in GAM_REG_MC_BOOT_0: architecture 0x01, implementation 0x00,
// revision 1.0.
inline constexpr mmio::ChipIdentity kSoftwareChipIdentity = {0x01, 0x00, 0x01, 0x00};

class Gpu
{
public:
    // Construct a software GPU with a stable ordinal, an issued handle, and the given PCI identity fields.
    Gpu(int ordinal, GAMgpu handle, std::uint16_t pciVendorId, std::uint16_t pciDeviceId, std::uint32_t pciClassCode);

    // Destroy the register file, the command processor, the GMMU, the device memory, and the GPC, TPC, and SM tree
    // owned by this GPU.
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

    // Return the system-memory bus port owned by this GPU.
    const memory::SystemMemory* getSystemMemory() const;

    // Return the mutable system-memory bus port owned by this GPU.
    memory::SystemMemory* getSystemMemory();

    // Return the physical-memory dispatcher owned by this GPU, or null if none has been created.
    const memory::PhysicalMemory* getPhysicalMemory() const;

    // Return the mutable physical-memory dispatcher owned by this GPU, or null if none has been created.
    memory::PhysicalMemory* getPhysicalMemory();

    // Connect or disconnect the system-memory bus. Takes m_mutex once. A null pInterface disconnects.
    GAMresult setSystemMemoryInterface(const GAMsystemMemoryInterface* pInterface);

    // Create the GMMU bound to this GPU's device memory. On failure, leave this GPU with no GMMU.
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

    // Create the register file bound to this GPU's device memory. It is created after the command processor because
    // register banks control the other units. On failure, leave this GPU with no register file.
    GAMresult createRegisterFile();

    // Return the register file owned by this GPU, or null if none has been created.
    const mmio::RegisterFile* getRegisterFile() const;

    // Return the mutable register file owned by this GPU, or null if none has been created.
    mmio::RegisterFile* getRegisterFile();

    // Write the value of attribute into *pValue. Takes m_mutex once.
    GAMresult getAttribute(GAMgpuAttribute attribute, std::uint64_t* pValue) const;

    // Copy size bytes from physical address physAddr into pDst. Takes m_mutex once.
    GAMresult readPhysicalMemory(std::uint64_t physAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into physical address physAddr. Takes m_mutex once.
    GAMresult writePhysicalMemory(std::uint64_t physAddr, const void* pSrc, std::size_t size);

    // Read the 32-bit register at the register-space offset into *pValue. Takes m_mutex once.
    GAMresult readRegister(std::uint32_t offset, std::uint32_t* pValue) const;

    // Write value to the 32-bit register at the register-space offset. Takes m_mutex once.
    GAMresult writeRegister(std::uint32_t offset, std::uint32_t value);

    // Copy size bytes from virtual address virtAddr through the bound host window into pDst. Takes m_mutex once.
    GAMresult readMemory(std::uint64_t virtAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into virtual address virtAddr through the bound host window. Takes m_mutex once.
    GAMresult writeMemory(std::uint64_t virtAddr, const void* pSrc, std::size_t size);

    // Reset the register file, the command processor, GMMU translation state, and device memory, then walk owned
    // GPCs. The object, handle, topology, device memory, system-memory port, command processor, GMMU, and register
    // file remain valid.
    // Takes m_mutex once.
    void reset();

private:
    // Destroy owned GPCs and release the GPC array.
    void destroyTopology();

    // Destroy the owned device memory and physical-memory dispatcher.
    void destroyDeviceMemory();

    // Connect or disconnect the system-memory bus. Caller holds m_mutex.
    GAMresult setSystemMemoryInterfaceLocked(const GAMsystemMemoryInterface* pInterface);

    // Destroy the owned GMMU.
    void destroyGmmu();

    // Destroy the owned command processor.
    void destroyCmdProcessor();

    // Destroy the owned register file.
    void destroyRegisterFile();

    // Write the value of attribute into *pValue. Caller holds m_mutex.
    GAMresult getAttributeLocked(GAMgpuAttribute attribute, std::uint64_t* pValue) const;

    // Copy size bytes from physical address physAddr into pDst. Caller holds m_mutex.
    GAMresult readPhysicalMemoryLocked(std::uint64_t physAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into physical address physAddr. Caller holds m_mutex.
    GAMresult writePhysicalMemoryLocked(std::uint64_t physAddr, const void* pSrc, std::size_t size);

    // Read the 32-bit register at the register-space offset into *pValue. Caller holds m_mutex.
    GAMresult readRegisterLocked(std::uint32_t offset, std::uint32_t* pValue) const;

    // Write value to the 32-bit register at the register-space offset. Caller holds m_mutex.
    GAMresult writeRegisterLocked(std::uint32_t offset, std::uint32_t value);

    // Translate every page of [virtAddr, virtAddr + size) from the committed host window page directory base and write
    // the physical address of each page's part of the access to pPhysAddrs[0 .. pageCount - 1]. Caller holds m_mutex.
    GAMresult translateRangeLocked(std::uint64_t  virtAddr,
                                   std::size_t    size,
                                   std::uint64_t* pPhysAddrs,
                                   std::uint64_t  pageCount) const;

    // Copy size bytes from virtual address virtAddr through the bound host window into pDst. Caller holds m_mutex.
    GAMresult readMemoryLocked(std::uint64_t virtAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into virtual address virtAddr through the bound host window. Caller holds m_mutex.
    GAMresult writeMemoryLocked(std::uint64_t virtAddr, const void* pSrc, std::size_t size);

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

    // Owned system-memory bus port. Always present for the lifetime of the GPU.
    memory::SystemMemory m_systemMemory;

    // Owned physical-memory dispatcher, or null when this GPU has no device memory.
    memory::PhysicalMemory* m_pPhysicalMemory;

    // Owned GMMU, or null when this GPU has no GMMU.
    gmmu::Gmmu* m_pGmmu;

    // Owned command processor, or null when this GPU has no command processor.
    cp::CmdProcessor* m_pCmdProcessor;

    // Owned register file, or null when this GPU has no register file.
    mmio::RegisterFile* m_pRegisterFile;
};

} // namespace core
} // namespace gam

#endif /* OPENGAM_CORE_GAM_GPU_H */
