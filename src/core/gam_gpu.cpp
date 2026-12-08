/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_gpu.h"

#include "gam_assert.h"
#include "gam_log.h"
#include "gam_settings.h"

#include <algorithm>
#include <new>

namespace gam
{
namespace core
{

// Number of page translations a host window access keeps on the stack before it allocates a larger array.
constexpr std::uint64_t kInlineTranslatedPageCount = 16;

// =====================================================================================================================
Gpu::Gpu(int ordinal, GAMgpu handle, std::uint16_t pciVendorId, std::uint16_t pciDeviceId, std::uint32_t pciClassCode)
    : m_ordinal(ordinal)
    , m_handle(handle)
    , m_pciVendorId(pciVendorId)
    , m_pciDeviceId(pciDeviceId)
    , m_pciClassCode(pciClassCode)
    , m_gpcCount(0)
    , m_tpcCountPerGpc(0)
    , m_smCountPerTpc(0)
    , m_pGpcs(nullptr)
    , m_pPhysicalMemory(nullptr)
    , m_pGmmu(nullptr)
    , m_pCmdProcessor(nullptr)
    , m_pRegisterFile(nullptr)
{
    pthread_mutex_init(&m_mutex, nullptr);
}

// =====================================================================================================================
Gpu::~Gpu()
{
    destroyRegisterFile();
    destroyCmdProcessor();
    destroyGmmu();
    destroyDeviceMemory();
    destroyTopology();
    pthread_mutex_destroy(&m_mutex);
}

// =====================================================================================================================
int Gpu::ordinal() const
{
    return m_ordinal;
}

// =====================================================================================================================
GAMgpu Gpu::handle() const
{
    return m_handle;
}

// =====================================================================================================================
std::uint16_t Gpu::pciVendorId() const
{
    return m_pciVendorId;
}

// =====================================================================================================================
std::uint16_t Gpu::pciDeviceId() const
{
    return m_pciDeviceId;
}

// =====================================================================================================================
std::uint32_t Gpu::pciClassCode() const
{
    return m_pciClassCode;
}

// =====================================================================================================================
GAMresult Gpu::createTopology(int gpcCount, int tpcCountPerGpc, int smCountPerTpc)
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pGpcs != nullptr) || (gpcCount < 1) || (gpcCount > util::settings::kMaxGpcCount) || (tpcCountPerGpc < 1) ||
        (tpcCountPerGpc > util::settings::kMaxTpcCountPerGpc) || (smCountPerTpc < 1) ||
        (smCountPerTpc > util::settings::kMaxSmCountPerTpc))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu topology, result=%d", result);
        return result;
    }

    gpc::Gpc** pGpcs = new (std::nothrow) gpc::Gpc*[gpcCount];
    if (pGpcs == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create gpu topology, result=%d", result);
        return result;
    }

    for (int i = 0; i < gpcCount; ++i)
    {
        pGpcs[i] = nullptr;
    }

    m_pGpcs          = pGpcs;
    m_gpcCount       = 0;
    m_tpcCountPerGpc = tpcCountPerGpc;
    m_smCountPerTpc  = smCountPerTpc;

    for (int i = 0; i < gpcCount; ++i)
    {
        gpc::Gpc* pGpc = nullptr;
        result         = gpc::Gpc::create(&pGpc, i, tpcCountPerGpc, smCountPerTpc);
        if (result != GAM_SUCCESS)
        {
            destroyTopology();
            GAM_LOG_ERROR("failed to create gpu topology, result=%d", result);
            return result;
        }

        m_pGpcs[i] = pGpc;
        ++m_gpcCount;
    }

    return result;
}

// =====================================================================================================================
void Gpu::destroyTopology()
{
    if (m_pGpcs == nullptr)
    {
        return;
    }

    for (int i = 0; i < m_gpcCount; ++i)
    {
        delete m_pGpcs[i];
    }

    delete[] m_pGpcs;
    m_pGpcs          = nullptr;
    m_gpcCount       = 0;
    m_tpcCountPerGpc = 0;
    m_smCountPerTpc  = 0;
}

// =====================================================================================================================
int Gpu::gpcCount() const
{
    return m_gpcCount;
}

// =====================================================================================================================
const gpc::Gpc* Gpu::getGpc(int index) const
{
    if ((index < 0) || (index >= m_gpcCount) || (m_pGpcs == nullptr))
    {
        return nullptr;
    }

    return m_pGpcs[index];
}

// =====================================================================================================================
gpc::Gpc* Gpu::getGpc(int index)
{
    return const_cast<gpc::Gpc*>(static_cast<const Gpu*>(this)->getGpc(index));
}

// =====================================================================================================================
int Gpu::smCount() const
{
    return m_gpcCount * m_tpcCountPerGpc * m_smCountPerTpc;
}

// =====================================================================================================================
void Gpu::reset()
{
    pthread_mutex_lock(&m_mutex);
    resetLocked();
    pthread_mutex_unlock(&m_mutex);
}

// =====================================================================================================================
void Gpu::resetLocked()
{
    // TODO: Drain and free per-GPU work when the GPU model owns outstanding work.
    // Registers are reset first because register banks control the units reset after them.
    if (m_pRegisterFile != nullptr)
    {
        m_pRegisterFile->reset();
    }

    if (m_pCmdProcessor != nullptr)
    {
        m_pCmdProcessor->reset();
    }

    if (m_pGmmu != nullptr)
    {
        m_pGmmu->reset();
    }

    if (m_pPhysicalMemory != nullptr)
    {
        m_pPhysicalMemory->resetDeviceMemory();
    }

    for (int i = 0; i < m_gpcCount; ++i)
    {
        m_pGpcs[i]->reset();
    }
}

// =====================================================================================================================
GAMresult Gpu::createDeviceMemory(std::uint64_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (m_pPhysicalMemory != nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu device memory, result=%d", result);
        return result;
    }

    memory::PhysicalMemory* pPhysicalMemory = nullptr;
    result                                  = memory::PhysicalMemory::create(&pPhysicalMemory, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu device memory, result=%d", result);
        return result;
    }

    m_pPhysicalMemory = pPhysicalMemory;
    return result;
}

// =====================================================================================================================
void Gpu::destroyDeviceMemory()
{
    if (m_pPhysicalMemory == nullptr)
    {
        return;
    }

    delete m_pPhysicalMemory;
    m_pPhysicalMemory = nullptr;
}

// =====================================================================================================================
const memory::PhysicalMemory* Gpu::getPhysicalMemory() const
{
    return m_pPhysicalMemory;
}

// =====================================================================================================================
memory::PhysicalMemory* Gpu::getPhysicalMemory()
{
    return const_cast<memory::PhysicalMemory*>(static_cast<const Gpu*>(this)->getPhysicalMemory());
}

// =====================================================================================================================
GAMresult Gpu::setSystemMemoryInterface(const GAMsystemMemoryInterface* pInterface)
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = setSystemMemoryInterfaceLocked(pInterface);
    pthread_mutex_unlock(&m_mutex);

    return result;
}

// =====================================================================================================================
GAMresult Gpu::setSystemMemoryInterfaceLocked(const GAMsystemMemoryInterface* pInterface)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    m_pPhysicalMemory->setSystemMemoryInterface(pInterface);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::createGmmu()
{
    GAMresult result = GAM_SUCCESS;

    if (m_pGmmu != nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu gmmu, result=%d", result);
        return result;
    }

    if (m_pPhysicalMemory == nullptr)
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to create gpu gmmu, result=%d", result);
        return result;
    }

    gmmu::Gmmu* pGmmu = nullptr;
    result            = gmmu::Gmmu::create(&pGmmu, m_pPhysicalMemory);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu gmmu, result=%d", result);
        return result;
    }

    m_pGmmu = pGmmu;
    return result;
}

// =====================================================================================================================
void Gpu::destroyGmmu()
{
    if (m_pGmmu == nullptr)
    {
        return;
    }

    delete m_pGmmu;
    m_pGmmu = nullptr;
}

// =====================================================================================================================
GAMresult Gpu::createCmdProcessor()
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pCmdProcessor != nullptr) || (m_pGmmu == nullptr) || (m_pPhysicalMemory == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu command processor, result=%d", result);
        return result;
    }

    cp::CmdProcessor* pCmdProcessor = nullptr;
    result                          = cp::CmdProcessor::create(&pCmdProcessor, m_pGmmu, m_pPhysicalMemory);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu command processor, result=%d", result);
        return result;
    }

    m_pCmdProcessor = pCmdProcessor;
    return result;
}

// =====================================================================================================================
void Gpu::destroyCmdProcessor()
{
    if (m_pCmdProcessor == nullptr)
    {
        return;
    }

    delete m_pCmdProcessor;
    m_pCmdProcessor = nullptr;
}

// =====================================================================================================================
const cp::CmdProcessor* Gpu::getCmdProcessor() const
{
    return m_pCmdProcessor;
}

// =====================================================================================================================
cp::CmdProcessor* Gpu::getCmdProcessor()
{
    return const_cast<cp::CmdProcessor*>(static_cast<const Gpu*>(this)->getCmdProcessor());
}

// =====================================================================================================================
GAMresult Gpu::createRegisterFile()
{
    GAMresult result = GAM_SUCCESS;

    if (m_pRegisterFile != nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu register file, result=%d", result);
        return result;
    }

    if ((m_pPhysicalMemory == nullptr) || (m_pGmmu == nullptr) || (m_pCmdProcessor == nullptr))
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to create gpu register file, result=%d", result);
        return result;
    }

    mmio::RegisterFile* pRegisterFile = nullptr;
    result =
        mmio::RegisterFile::create(&pRegisterFile, kSoftwareChipIdentity, m_pPhysicalMemory, m_pGmmu, m_pCmdProcessor);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu register file, result=%d", result);
        return result;
    }

    m_pRegisterFile = pRegisterFile;
    return result;
}

// =====================================================================================================================
void Gpu::destroyRegisterFile()
{
    if (m_pRegisterFile == nullptr)
    {
        return;
    }

    delete m_pRegisterFile;
    m_pRegisterFile = nullptr;
}

// =====================================================================================================================
const mmio::RegisterFile* Gpu::getRegisterFile() const
{
    return m_pRegisterFile;
}

// =====================================================================================================================
mmio::RegisterFile* Gpu::getRegisterFile()
{
    return const_cast<mmio::RegisterFile*>(static_cast<const Gpu*>(this)->getRegisterFile());
}

// =====================================================================================================================
const gmmu::Gmmu* Gpu::getGmmu() const
{
    return m_pGmmu;
}

// =====================================================================================================================
gmmu::Gmmu* Gpu::getGmmu()
{
    return const_cast<gmmu::Gmmu*>(static_cast<const Gpu*>(this)->getGmmu());
}

// =====================================================================================================================
GAMresult Gpu::getAttribute(GAMgpuAttribute attribute, std::uint64_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = getAttributeLocked(attribute, pValue);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::getAttributeLocked(GAMgpuAttribute attribute, std::uint64_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pValue != nullptr);

    switch (static_cast<std::uint32_t>(attribute))
    {
    case GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE: {
        GAM_ASSERT(m_pPhysicalMemory != nullptr);
        *pValue = m_pPhysicalMemory->getDeviceMemorySize();
        return result;
    }
    default:
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get gpu attribute, result=%d", result);
        return result;
    }
}

// =====================================================================================================================
GAMresult Gpu::readPhysicalMemory(std::uint64_t physAddr, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = readPhysicalMemoryLocked(physAddr, pDst, size);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::readPhysicalMemoryLocked(std::uint64_t physAddr, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    result = m_pPhysicalMemory->read(memory::Aperture::DeviceMemory, physAddr, pDst, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read device memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gpu::writePhysicalMemory(std::uint64_t physAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = writePhysicalMemoryLocked(physAddr, pSrc, size);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::writePhysicalMemoryLocked(std::uint64_t physAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    result = m_pPhysicalMemory->write(memory::Aperture::DeviceMemory, physAddr, pSrc, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write device memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gpu::readRegister(std::uint32_t offset, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = readRegisterLocked(offset, pValue);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::readRegisterLocked(std::uint32_t offset, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pRegisterFile != nullptr);
    result = m_pRegisterFile->read(offset, pValue);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read register file, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gpu::writeRegister(std::uint32_t offset, std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = writeRegisterLocked(offset, value);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::writeRegisterLocked(std::uint32_t offset, std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pRegisterFile != nullptr);
    result = m_pRegisterFile->write(offset, value);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write register file, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gpu::readMemory(std::uint64_t virtAddr, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = readMemoryLocked(virtAddr, pDst, size);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::writeMemory(std::uint64_t virtAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = writeMemoryLocked(virtAddr, pSrc, size);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::translateRangeLocked(std::uint64_t     virtAddr,
                                    std::size_t       size,
                                    std::uint64_t*    pPhysAddrs,
                                    memory::Aperture* pLeafApertures,
                                    std::uint64_t     pageCount) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pGmmu != nullptr);
    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    GAM_ASSERT(m_pRegisterFile != nullptr);
    GAM_ASSERT(pPhysAddrs != nullptr);
    GAM_ASSERT(pLeafApertures != nullptr);

    const mmio::BusBank& busBank = m_pRegisterFile->getBusBank();
    GAM_ASSERT(busBank.getHostWindowMode() == mmio::HostWindowMode::Virtual);

    const memory::Aperture pageDirectoryAperture = busBank.getHostWindowPageDirectoryAperture();
    const std::uint64_t    pageDirectoryBase     = busBank.getHostWindowPageDirectoryBase();
    const std::uint64_t    memSize               = m_pPhysicalMemory->getDeviceMemorySize();
    std::uint64_t          pageVirtAddr          = virtAddr & ~(gmmu::kPageSize - 1U);
    std::uint64_t          offset                = virtAddr & (gmmu::kPageSize - 1U);
    std::uint64_t          remaining             = static_cast<std::uint64_t>(size);
    for (std::uint64_t page = 0; page < pageCount; ++page)
    {
        const std::uint64_t chunkSize    = std::min(gmmu::kPageSize - offset, remaining);
        std::uint64_t       physAddr     = 0;
        memory::Aperture    leafAperture = memory::Aperture::DeviceMemory;
        result                           = m_pGmmu->translateFromPageDirectoryBase(
            pageDirectoryAperture, pageDirectoryBase, pageVirtAddr + offset, &physAddr, &leafAperture);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to translate virtual address range, result=%d", result);
            return result;
        }

        // Device-memory leaves are range-checked here. System-memory leaves are checked by the bus port on access.
        if (leafAperture == memory::Aperture::DeviceMemory)
        {
            if ((physAddr > memSize) || (chunkSize > (memSize - physAddr)))
            {
                result = GAM_ERROR_NOT_MAPPED;
                GAM_LOG_ERROR("failed to translate virtual address range, result=%d", result);
                return result;
            }
        }

        pPhysAddrs[page]     = physAddr;
        pLeafApertures[page] = leafAperture;
        pageVirtAddr += gmmu::kPageSize;
        remaining -= chunkSize;
        offset = 0;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gpu::readMemoryLocked(std::uint64_t virtAddr, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    GAM_ASSERT(m_pRegisterFile != nullptr);
    GAM_ASSERT(pDst != nullptr);
    GAM_ASSERT(gmmu::isVirtualAddressInRange(virtAddr));

    // The host window translates only after a virtual-mode binding has been committed.
    if (m_pRegisterFile->getBusBank().getHostWindowMode() != mmio::HostWindowMode::Virtual)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read virtual memory, result=%d", result);
        return result;
    }

    if (size == 0U)
    {
        return result;
    }

    const std::uint64_t offset = virtAddr & (gmmu::kPageSize - 1U);
    const std::uint64_t pageCount =
        (offset + static_cast<std::uint64_t>(size) + gmmu::kPageSize - 1U) / gmmu::kPageSize;
    std::uint64_t     inlinePhysAddrs[kInlineTranslatedPageCount];
    memory::Aperture  inlineLeafApertures[kInlineTranslatedPageCount];
    std::uint64_t*    pPhysAddrs     = inlinePhysAddrs;
    memory::Aperture* pLeafApertures = inlineLeafApertures;
    if (pageCount > kInlineTranslatedPageCount)
    {
        pPhysAddrs = new (std::nothrow) std::uint64_t[pageCount];
        if (pPhysAddrs == nullptr)
        {
            result = GAM_ERROR_OUT_OF_MEMORY;
            GAM_LOG_ERROR("failed to read virtual memory, result=%d", result);
            return result;
        }

        pLeafApertures = new (std::nothrow) memory::Aperture[pageCount];
        if (pLeafApertures == nullptr)
        {
            delete[] pPhysAddrs;
            result = GAM_ERROR_OUT_OF_MEMORY;
            GAM_LOG_ERROR("failed to read virtual memory, result=%d", result);
            return result;
        }
    }

    // Translate every page before copying, so a failed translation leaves pDst unchanged.
    result = translateRangeLocked(virtAddr, size, pPhysAddrs, pLeafApertures, pageCount);
    if (result == GAM_SUCCESS)
    {
        std::uint8_t* pBytes     = static_cast<std::uint8_t*>(pDst);
        std::uint64_t pageOffset = offset;
        std::uint64_t remaining  = static_cast<std::uint64_t>(size);
        for (std::uint64_t page = 0; (page < pageCount) && (result == GAM_SUCCESS); ++page)
        {
            const std::uint64_t chunkSize = std::min(gmmu::kPageSize - pageOffset, remaining);
            result                        = m_pPhysicalMemory->read(
                pLeafApertures[page], pPhysAddrs[page], pBytes, static_cast<std::size_t>(chunkSize));
            pBytes += chunkSize;
            remaining -= chunkSize;
            pageOffset = 0;
        }
    }

    if (pPhysAddrs != inlinePhysAddrs)
    {
        delete[] pPhysAddrs;
        delete[] pLeafApertures;
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read virtual memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gpu::writeMemoryLocked(std::uint64_t virtAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    GAM_ASSERT(m_pRegisterFile != nullptr);
    GAM_ASSERT(pSrc != nullptr);
    GAM_ASSERT(gmmu::isVirtualAddressInRange(virtAddr));

    // The host window translates only after a virtual-mode binding has been committed.
    if (m_pRegisterFile->getBusBank().getHostWindowMode() != mmio::HostWindowMode::Virtual)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write virtual memory, result=%d", result);
        return result;
    }

    if (size == 0U)
    {
        return result;
    }

    const std::uint64_t offset = virtAddr & (gmmu::kPageSize - 1U);
    const std::uint64_t pageCount =
        (offset + static_cast<std::uint64_t>(size) + gmmu::kPageSize - 1U) / gmmu::kPageSize;
    std::uint64_t     inlinePhysAddrs[kInlineTranslatedPageCount];
    memory::Aperture  inlineLeafApertures[kInlineTranslatedPageCount];
    std::uint64_t*    pPhysAddrs     = inlinePhysAddrs;
    memory::Aperture* pLeafApertures = inlineLeafApertures;
    if (pageCount > kInlineTranslatedPageCount)
    {
        pPhysAddrs = new (std::nothrow) std::uint64_t[pageCount];
        if (pPhysAddrs == nullptr)
        {
            result = GAM_ERROR_OUT_OF_MEMORY;
            GAM_LOG_ERROR("failed to write virtual memory, result=%d", result);
            return result;
        }

        pLeafApertures = new (std::nothrow) memory::Aperture[pageCount];
        if (pLeafApertures == nullptr)
        {
            delete[] pPhysAddrs;
            result = GAM_ERROR_OUT_OF_MEMORY;
            GAM_LOG_ERROR("failed to write virtual memory, result=%d", result);
            return result;
        }
    }

    // Translate every page before writing, so a failed translation leaves memory unchanged. The stored translations are
    // used for the copy, so bytes written here that overwrite page-table entries do not change where the rest of this
    // access goes.
    result = translateRangeLocked(virtAddr, size, pPhysAddrs, pLeafApertures, pageCount);
    if (result == GAM_SUCCESS)
    {
        const std::uint8_t* pBytes     = static_cast<const std::uint8_t*>(pSrc);
        std::uint64_t       pageOffset = offset;
        std::uint64_t       remaining  = static_cast<std::uint64_t>(size);
        for (std::uint64_t page = 0; (page < pageCount) && (result == GAM_SUCCESS); ++page)
        {
            const std::uint64_t chunkSize = std::min(gmmu::kPageSize - pageOffset, remaining);
            result                        = m_pPhysicalMemory->write(
                pLeafApertures[page], pPhysAddrs[page], pBytes, static_cast<std::size_t>(chunkSize));
            pBytes += chunkSize;
            remaining -= chunkSize;
            pageOffset = 0;
        }
    }

    if (pPhysAddrs != inlinePhysAddrs)
    {
        delete[] pPhysAddrs;
        delete[] pLeafApertures;
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write virtual memory, result=%d", result);
        return result;
    }

    return result;
}

} // namespace core
} // namespace gam
