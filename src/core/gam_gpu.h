/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_gpu.h
 * @brief Internal representation of one physical software GPU.
 *
 * A `gam::core::Gpu` is a physical GPU and corresponds to a single PCIe function. It stores a stable ordinal, an
 * issued public handle, and a minimal PCI identity. It owns a uniform GPC, TPC, and SM tree, one physical-memory object
 * (device store and system-memory bus port), one GMMU, one copy engine, one command processor with its channels, BAR1
 * and BAR2 windows, and one register file. Inbound BAR1 and BAR2 accesses go through those windows after software
 * commits a bind in the function-register bank. Channels are bound by runlists submitted through the register file's
 * RUNLIST bank. A doorbell write drives the command processor, which decodes push-buffer methods and runs copy-engine
 * methods by logical steps through the command-processor fetch units in the same call. One worker thread owned by this
 * GPU executes queued compute grids after the scheduling method returns. Boundary methods may be called concurrently
 * from multiple threads. The caller must guarantee that no call is in flight on this GPU during reset or destruction.
 */

#ifndef OPENGAM_CORE_GAM_GPU_H
#define OPENGAM_CORE_GAM_GPU_H

#include "gam_aperture.h"
#include "gam_bar.h"
#include "gam_cmd_processor.h"
#include "gam_compute_engine.h"
#include "gam_copy_engine.h"
#include "gam_gmmu.h"
#include "gam_gpc.h"
#include "gam_pci_fabric.h"
#include "gam_physical_memory.h"
#include "gam_register_file.h"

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
    // Construct a software GPU with a stable ordinal, an issued handle, the given PCI identity fields, and a non-owning
    // pointer to the process PCI fabric used for bus routing.
    Gpu(int                ordinal,
        GAMgpu             handle,
        std::uint16_t      pciVendorId,
        std::uint16_t      pciDeviceId,
        std::uint32_t      pciClassCode,
        fabric::PciFabric* pPciFabric = nullptr);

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

    // Create the physical memory with a device-memory store of the given size in bytes. On failure, leave this GPU with
    // no physical memory.
    GAMresult createDeviceMemory(std::uint64_t size);

    // Return the physical memory owned by this GPU, or null if none has been created.
    const memory::PhysicalMemory* getPhysicalMemory() const;

    // Return the mutable physical memory owned by this GPU, or null if none has been created.
    memory::PhysicalMemory* getPhysicalMemory();

    // Connect or disconnect the system-memory bus. Takes m_mutex once. A null pInterface disconnects.
    GAMresult setSystemMemoryInterface(const GAMsystemMemoryInterface* pInterface);

    // Create the GMMU bound to this GPU's physical memory. On failure, leave this GPU with no GMMU.
    GAMresult createGmmu();

    // Return the GMMU owned by this GPU, or null if none has been created.
    const gmmu::Gmmu* getGmmu() const;

    // Return the mutable GMMU owned by this GPU, or null if none has been created.
    gmmu::Gmmu* getGmmu();

    // Create the copy engine bound to this GPU's GMMU and physical memory. On failure, leave this GPU with no copy
    // engine.
    GAMresult createCopyEngine();

    // Return the copy engine owned by this GPU, or null if none has been created.
    const ce::CopyEngine* getCopyEngine() const;

    // Return the mutable copy engine owned by this GPU, or null if none has been created.
    ce::CopyEngine* getCopyEngine();

    // Create the compute engine bound to this GPU's GPU Memory Management Unit (GMMU), physical memory, and Graphics
    // Processing Cluster (GPC) 0 / Texture Processing Cluster (TPC) 0 / Streaming Multiprocessor (SM) 0. Starts the
    // compute worker thread. On failure, leave this GPU with no compute engine.
    GAMresult createComputeEngine();

    // Return the compute engine owned by this GPU, or null if none has been created.
    const compute::ComputeEngine* getComputeEngine() const;

    // Return the mutable compute engine owned by this GPU, or null if none has been created.
    compute::ComputeEngine* getComputeEngine();

    // Create the command processor bound to this GPU's GMMU, physical memory, copy engine, and compute engine. On
    // failure, leave this GPU with no command processor.
    GAMresult createCmdProcessor();

    // Return the command processor owned by this GPU, or null if none has been created.
    const cp::CmdProcessor* getCmdProcessor() const;

    // Return the mutable command processor owned by this GPU, or null if none has been created.
    cp::CmdProcessor* getCmdProcessor();

    // Create BAR1 and BAR2 windows of the given sizes bound to this GPU's physical memory and GMMU. On failure, leave
    // this GPU with no BAR windows.
    GAMresult createBars(std::uint64_t bar1Size, std::uint64_t bar2Size);

    // Return BAR1, or null if none has been created.
    const bar::Bar* getBar1() const;

    // Return mutable BAR1, or null if none has been created.
    bar::Bar* getBar1();

    // Return BAR2, or null if none has been created.
    const bar::Bar* getBar2() const;

    // Return mutable BAR2, or null if none has been created.
    bar::Bar* getBar2();

    // Bind this GPU's physical memory to the process bus router. Call after createDeviceMemory.
    void bindBusRouter();

    // Take the per-GPU lock for fabric inbound routing. Caller holds the fabric lock and does not already hold
    // this GPU lock.
    void lockBarAccess() const;

    // Release the per-GPU lock taken by lockBarAccess.
    void unlockBarAccess() const;

    // Copy size bytes from BAR offset into pDst. Caller holds this GPU lock.
    GAMresult readBarLocked(GAMbar bar, std::uint64_t offset, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into BAR offset. Caller holds this GPU lock.
    GAMresult writeBarLocked(GAMbar bar, std::uint64_t offset, const void* pSrc, std::size_t size);

    // Return the physical-memory object. Caller holds this GPU lock.
    memory::PhysicalMemory* getPhysicalMemoryLocked();

    // Create the register file bound to this GPU's physical memory, GMMU, command processor, and BAR windows. It is
    // created after the BAR windows because the function-register bank commits into them. On failure, leave this GPU
    // with no register file.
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

    // Copy size bytes from BAR offset through the selected BAR window into pDst. Takes m_mutex once.
    GAMresult readBar(GAMbar bar, std::uint64_t offset, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into BAR offset through the selected BAR window. Takes m_mutex once.
    GAMresult writeBar(GAMbar bar, std::uint64_t offset, const void* pSrc, std::size_t size);

    // Reset the register file (and therefore the BAR bind state), the command processor, compute engine, copy engine,
    // GMMU translation state, and device memory, then walk owned GPCs. The object, handle, topology, device memory,
    // system-memory port, command processor, compute engine, copy engine, GMMU, BAR windows, and register file remain
    // valid. Takes m_mutex once.
    void reset();

    // Pause the compute worker before it takes the next queued grid. Internal test control; not a public C ABI.
    void pauseComputeWorker() const;

    // Allow the paused compute worker to take queued grids again. Internal test control; not a public C ABI.
    void resumeComputeWorker() const;

    // Wait until the compute queue is empty and the worker is not executing a grid. Internal test control; not a public
    // C ABI. Does not wait for channels stopped on an unsatisfied Host semaphore acquire.
    void waitComputeQueueIdle() const;

    // Wait until no channel holds an active Host semaphore acquire wait snapshot. Internal test control; not a public
    // C ABI. The GPU worker must be allowed to run (not paused) or this wait never completes while an acquire is
    // active.
    void waitUntilNoAcquireWaiters() const;

private:
    // Destroy owned GPCs and release the GPC array.
    void destroyTopology();

    // Destroy the owned physical memory.
    void destroyDeviceMemory();

    // Connect or disconnect the system-memory bus. Caller holds m_mutex.
    GAMresult setSystemMemoryInterfaceLocked(const GAMsystemMemoryInterface* pInterface);

    // Destroy the owned GMMU.
    void destroyGmmu();

    // Destroy the owned copy engine.
    void destroyCopyEngine();

    // Destroy the owned compute engine.
    void destroyComputeEngine();

    // Destroy the owned command processor.
    void destroyCmdProcessor();

    // Destroy the owned register file.
    void destroyRegisterFile();

    // Destroy the owned BAR windows.
    void destroyBars();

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

    // Return the BAR selected by bar. Caller holds m_mutex. bar must be BAR1 or BAR2.
    bar::Bar* getBarLocked(GAMbar bar);

    // Return the const BAR selected by bar. Caller holds m_mutex. bar must be BAR1 or BAR2.
    const bar::Bar* getBarLocked(GAMbar bar) const;

    // Reset owned components. Caller holds m_mutex.
    void resetLocked();

    // pthread entry for the compute worker thread.
    static void* computeWorkerThreadMain(void* pArg);

    // Compute worker loop. Takes and releases m_mutex around waits, each grid, and acquire retries.
    void computeWorkerLoop();

    // Wait on m_computeWorkerCond for up to retryIntervalNs, or until signaled. Caller holds m_mutex.
    void waitComputeWorkerForAcquireRetryLocked(long retryIntervalNs);

    // Service fetch units from the worker when not already inside a nested service. Caller holds m_mutex.
    void serviceFetchUnitsFromWorkerLocked();

    // True when the compute queue has work or a channel is stopped on acquire. Caller holds m_mutex.
    bool computeWorkerHasRunnableWorkLocked() const;

    // Start the compute worker thread. Caller owns m_pComputeEngine.
    GAMresult startComputeWorker();

    // Request the compute worker to stop, wake it, and join without holding m_mutex.
    void stopComputeWorkerAndJoin();

    // Serializes every boundary call on this GPU. Not recursive. Initialized in the constructor.
    mutable pthread_mutex_t m_mutex;

    // Wakes the compute worker when work is queued, pause clears, or stop is requested. Mutable for const test waits.
    mutable pthread_cond_t m_computeWorkerCond;

    // Compute worker thread handle. Meaningful when m_computeWorkerStarted is true.
    pthread_t m_computeWorkerThread;

    // True after a successful pthread_create for the compute worker.
    bool m_computeWorkerStarted;

    // True when the compute worker should exit.
    bool m_computeWorkerStop;

    // True when the compute worker must not take the next queued grid. Mutable so const test controls may pause.
    mutable bool m_computeWorkerPaused;

    // True while the compute worker is executing a popped grid under m_mutex. Mutable for waitComputeQueueIdle.
    mutable bool m_computeWorkerExecuting;

    // True while the compute worker is inside serviceFetchUnits. Prevents a nested service call.
    bool m_computeWorkerServicingFetchUnits;

    // Non-owning process PCI fabric used for bus routing, or null in tests that construct a Gpu directly.
    fabric::PciFabric* m_pPciFabric;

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

    // Owned physical memory (device store and system-memory bus port), or null when this GPU has none.
    memory::PhysicalMemory* m_pPhysicalMemory;

    // Owned GMMU, or null when this GPU has no GMMU.
    gmmu::Gmmu* m_pGmmu;

    // Owned copy engine, or null when this GPU has no copy engine.
    ce::CopyEngine* m_pCopyEngine;

    // Owned compute engine, or null when this GPU has no compute engine.
    compute::ComputeEngine* m_pComputeEngine;

    // Owned command processor, or null when this GPU has no command processor.
    cp::CmdProcessor* m_pCmdProcessor;

    // Owned BAR1 window, or null when this GPU has no BAR windows.
    bar::Bar* m_pBar1;

    // Owned BAR2 window, or null when this GPU has no BAR windows.
    bar::Bar* m_pBar2;

    // Owned register file, or null when this GPU has no register file.
    mmio::RegisterFile* m_pRegisterFile;
};

} // namespace core
} // namespace gam

#endif /* OPENGAM_CORE_GAM_GPU_H */
