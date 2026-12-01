/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file opengam.h
 * @brief Public C ABI for OpenGAM (Open-Source GPU Architecture Model).
 *
 * Include this header to use the OpenGAM C API:
 *
 *     #include <opengam.h>
 *
 * The ABI is a stable C interface. This header exposes no C++ types, and C++ exceptions do not cross the ABI boundary.
 * All currently exported functions return a ::GAMresult and use the ::GAMAPI calling convention, as in `GAMresult
 * GAMAPI gamModelGetVersion(int* version)`. Opaque handles such as ::GAMgpu are declared in a dedicated section of
 * this header.
 *
 * The currently published entry points are ::gamInit, ::gamDeinit, ::gamModelGetVersion, ::gamGpuGetCount,
 * ::gamGpuGet, ::gamGpuCreate, ::gamGpuDestroy, ::gamGpuReset, ::gamGpuGetAttribute, ::gamGpuReadPhysicalMemory,
 * ::gamGpuWritePhysicalMemory, ::gamGpuReadMemory, ::gamGpuWriteMemory, ::gamMmuSetPageTableRoot, ::gamMmuTranslate,
 * ::gamMmuInvalidateAsid, and ::gamMmuInvalidatePage. Additional functions will be added to this header without
 * changing the meaning of existing symbols, result codes, or version encoding. New public functions must also be added
 * to `opengam.def`, to `opengam_macos.exports`, and to the function-pointer types in `opengam_typedefs.h`.
 *
 * Callers that load the shared library dynamically (`libopengam.so` or `libopengam.dylib`) should include
 * `opengam_typedefs.h` instead of this header alone.
 *
 * When building the shared library, define `GAM_BUILD_LIBRARY` so that public declarations use default visibility and
 * can be exported from `opengam.def` or `opengam_macos.exports`. Applications that include this header should not
 * define `GAM_BUILD_LIBRARY`.
 */

#ifndef __opengam_h__
#define __opengam_h__

#include <stddef.h>
#include <stdint.h>

/**
 * @def GAMAPI
 * @brief Calling convention for public entry points.
 *
 * Place this macro between the return type and the function name, the same way CUDA driver and runtime headers use
 * `CUDAAPI` / `CUDARTAPI`:
 *
 *     GAMresult GAMAPI gamModelGetVersion(int* version);
 *
 * It is empty on the supported platforms (Linux and macOS). Shared-library export is controlled by `opengam.def` on
 * Linux and by `opengam_macos.exports` on macOS, not by this macro. When `GAM_BUILD_LIBRARY` is defined, public
 * declarations in this header also receive default visibility so the linker can export the symbols named in those
 * files.
 */
#define GAMAPI

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__GNUC__) && defined(GAM_BUILD_LIBRARY)
#pragma GCC visibility push(default)
#endif

/**
 * @defgroup GAM_VERSION Version Management
 *
 * Compile-time and run-time identification of the OpenGAM library. The packed encoding is always (1000 * major + 10 *
 * minor). For example, OpenGAM 0.1 is 10 and OpenGAM 0.2 is 20.
 *
 * @{
 */

/** Compile-time major version of this header and library. */
#define GAM_MODEL_VERSION_MAJOR 0

/** Compile-time minor version of this header and library. */
#define GAM_MODEL_VERSION_MINOR 2

/**
 * Packed compile-time version: (1000 * ::GAM_MODEL_VERSION_MAJOR + 10 * ::GAM_MODEL_VERSION_MINOR).
 *
 * A program may compare this macro with the value returned by ::gamModelGetVersion to detect a header/library mismatch.
 */
#define GAM_MODEL_VERSION ((GAM_MODEL_VERSION_MAJOR * 1000) + (GAM_MODEL_VERSION_MINOR * 10))

/** @} */

/**
 * @defgroup GAM_PAGE_TABLE Page-table format
 *
 * Format of the page tables that the GMMU walks. Software builds page tables in device physical memory with
 * ::gamGpuWritePhysicalMemory and programs the root of an address space with ::gamMmuSetPageTableRoot. The model does
 * not allocate table pages or data pages.
 *
 * A virtual address has ::GAM_VIRTUAL_ADDRESS_BITS implemented bits and is translated through
 * ::GAM_PAGE_TABLE_LEVEL_COUNT levels of ::GAM_PAGE_SIZE table pages:
 *
 *     Level 0 (root)     : virtual-address bits 47:39
 *     Level 1            : virtual-address bits 38:30
 *     Level 2            : virtual-address bits 29:21
 *     Level 3 (leaf PTE) : virtual-address bits 20:12
 *     Page offset        : virtual-address bits 11:0
 *
 * The index at level L is `(virtAddr >> (12 + GAM_PAGE_TABLE_INDEX_BITS * (GAM_PAGE_TABLE_LEVEL_COUNT - 1 - L))) &
 * ((1 << GAM_PAGE_TABLE_INDEX_BITS) - 1)`, and the entry is at `tablePhysAddr + index * GAM_PAGE_TABLE_ENTRY_SIZE`.
 * Every PDE and PTE is one 64-bit entry: bit 0 is ::GAM_PAGE_TABLE_ENTRY_VALID, bits 11:1 are reserved and ignored by
 * the walker, and bits 63:12 (::GAM_PAGE_TABLE_ENTRY_ADDRESS_MASK) hold the page-aligned physical address of the next
 * table page (PDE) or of the leaf data page (PTE).
 *
 * @todo Define permission, aperture, and page-size fields in the reserved bits 11:1 when those capabilities are
 * modeled. Only 4 KiB pages are supported.
 *
 * @{
 */

/** Size in bytes of one OpenGAM page and of one page-table page. */
#define GAM_PAGE_SIZE 4096ULL

/** Number of implemented virtual-address bits. Bits 63:48 of a virtual address must be zero. */
#define GAM_VIRTUAL_ADDRESS_BITS 48

/** Number of page-table levels. Level 0 is the root and level 3 holds leaf PTEs. */
#define GAM_PAGE_TABLE_LEVEL_COUNT 4

/** Number of virtual-address index bits consumed at each page-table level. */
#define GAM_PAGE_TABLE_INDEX_BITS 9

/** Size in bytes of one PDE or PTE. */
#define GAM_PAGE_TABLE_ENTRY_SIZE 8ULL

/** Valid bit of a PDE or PTE. If clear, the walk fails. */
#define GAM_PAGE_TABLE_ENTRY_VALID 0x1ULL

/** Mask for the page-aligned physical address in bits 63:12 of a PDE or PTE. Bits 11:1 are reserved. */
#define GAM_PAGE_TABLE_ENTRY_ADDRESS_MASK 0xFFFFFFFFFFFFF000ULL

/** @} */

/**
 * @brief Result codes returned by every OpenGAM C ABI function.
 *
 * ::GAM_SUCCESS is zero and is the only success value. All failures are non-zero. The numeric values match the CUDA
 * driver API (`CUresult`) codes of the same meaning. Additional codes will be added when a later function needs them,
 * without changing the meaning or value of existing enumerators.
 */
typedef enum GAMresult_enum
{
    /**
     * The API call completed without errors.
     */
    GAM_SUCCESS = 0,

    /**
     * One or more parameters are not within an acceptable range of values. This includes a required pointer that is
     * null, a non-zero flags value passed to ::gamInit or ::gamGpuCreate, an out-of-range ordinal passed to
     * ::gamGpuGet, a ::gamGpuCreate call when ::GAM_MAX_GPUS GPUs are already registered, an out-of-range ASID, a
     * page-table root that is not page aligned, and a virtual address or virtual range outside the implemented
     * ::GAM_VIRTUAL_ADDRESS_BITS.
     */
    GAM_ERROR_INVALID_VALUE = 1,

    /**
     * The call could not allocate the memory it needed. ::gamGpuCreate returns this code when a new software GPU
     * cannot be allocated.
     */
    GAM_ERROR_OUT_OF_MEMORY = 2,

    /**
     * The library has not been initialized. Entry points that require a prior successful ::gamInit return this code
     * when init has never succeeded in this process. ::gamModelGetVersion does not return this code.
     */
    GAM_ERROR_NOT_INITIALIZED = 3,

    /**
     * The library has been deinitialized. Entry points that require a live initialized state return this code after
     * teardown, until a later successful ::gamInit. ::gamModelGetVersion does not return this code and remains
     * callable.
     */
    GAM_ERROR_DEINITIALIZED = 4,

    /**
     * This indicates that a map or register operation has failed.
     */
    GAM_ERROR_MAP_FAILED = 205,

    /**
     * This indicates that an unmap or unregister operation has failed.
     */
    GAM_ERROR_UNMAP_FAILED = 206,

    /**
     * This indicates that the resource is already mapped.
     */
    GAM_ERROR_ALREADY_MAPPED = 208,

    /**
     * This indicates that a resource is not mapped. The GMMU returns this code when an address space has no page-table
     * root, when the valid bit of a PDE or PTE is clear, or when a table entry lies outside device memory.
     * ::gamGpuReadMemory and ::gamGpuWriteMemory also return this code when a translated page lies outside device
     * memory.
     */
    GAM_ERROR_NOT_MAPPED = 211,

    /**
     * A resource handle passed to the API was not valid. Resource handles are opaque types such as ::GAMgpu, and later
     * opaque handles. ::gamGpuDestroy and ::gamGpuReset return this code for handle value 0, a handle that was never
     * issued, or a handle that was already destroyed.
     */
    GAM_ERROR_INVALID_HANDLE = 400,

    /**
     * A resource required by the call is not in a valid state to perform the requested operation. Internal interfaces
     * return this code when a GMMU has no device memory to walk, or when device memory has no backing store.
     */
    GAM_ERROR_ILLEGAL_STATE = 401,

    /**
     * An unexpected internal failure occurred. ::gamInit returns this code when process-exit teardown cannot be
     * registered, and the library is left uninitialized. ::gamGpuCreate returns this code when a GPU cannot be created
     * due to an unexpected internal failure.
     */
    GAM_ERROR_UNKNOWN = 999
} GAMresult;

/**
 * @defgroup GAM_TYPES Opaque handles
 *
 * Opaque integer handles that identify OpenGAM objects. Do not assume a handle value equals an ordinal or any other
 * visible index. New handle types will be added to this section without changing the meaning of existing types.
 *
 * @{
 */

/**
 * @brief Opaque integer handle for one physical GPU.
 *
 * A physical GPU corresponds to a single PCIe function. Obtain a handle from ::gamGpuGet or ::gamGpuCreate after a
 * successful ::gamInit. Do not assume the value equals an ordinal or any other visible index.
 */
typedef int GAMgpu;

/**
 * @brief Read-only hardware attributes of a physical GPU, queried with ::gamGpuGetAttribute.
 *
 * In C++ this enumeration has a fixed 32-bit underlying type, so a value that does not name a published attribute is
 * still a defined input. ::gamGpuGetAttribute returns ::GAM_ERROR_INVALID_VALUE for such a value.
 */
#if defined(__cplusplus)
enum GAMgpuAttribute_enum : uint32_t
#else
enum GAMgpuAttribute_enum
#endif
{
    /** Size in bytes of the device physical address space. The space starts at physical address 0. */
    GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE = 1,

    /** Number of GMMU address-space slots. Valid ASIDs are 0 through this value minus 1. */
    GAM_GPU_ATTRIBUTE_ADDRESS_SPACE_COUNT = 2,

    /**
     * Exclusive upper bound of published attribute identifiers. This value is not itself a queryable attribute.
     */
    GAM_GPU_ATTRIBUTE_MAX
};
typedef enum GAMgpuAttribute_enum GAMgpuAttribute;

/** @} */

/**
 * @brief Returns the OpenGAM model version.
 *
 * Writes the version number of the loaded OpenGAM library into \p *version. The version is encoded as (1000 * major +
 * 10 * minor). For example, OpenGAM 0.2 is 20.
 *
 * The value is the version of the library implementation, not merely the version of this header. Compare it with
 * ::GAM_MODEL_VERSION when a program needs to detect a header/library mismatch.
 *
 * This function is always callable. It does not require a device, a prior initialization call, or any other OpenGAM
 * object. A null \p version is rejected; on failure \p *version is not written.
 *
 * @param version Returns the packed OpenGAM model version. Must be non-null.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE
 */
GAMresult GAMAPI gamModelGetVersion(int* version);

/**
 * @brief Initializes the OpenGAM library.
 *
 * Loads process settings and applies the log output destination. \p flags must be 0. Any other value returns
 * ::GAM_ERROR_INVALID_VALUE, including when the library is already initialized. This call does not register a GPU;
 * GPUs are created with ::gamGpuCreate after a successful initialization.
 *
 * The call is idempotent: a second successful call returns ::GAM_SUCCESS and does not reload settings or create a
 * GPU. After ::gamDeinit, a later call with \p flags 0 starts a new initialized session.
 *
 * ::gamModelGetVersion does not require this call and remains usable before initialization and after teardown.
 *
 * @param flags Must be 0.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_UNKNOWN
 */
GAMresult GAMAPI gamInit(int flags);

/**
 * @brief Deinitializes the OpenGAM library.
 *
 * Destroys any remaining registered GPUs and tears down process settings and logging.
 *
 * The call is idempotent: if the library is uninitialized or already deinitialized, the function returns
 * ::GAM_SUCCESS. After a successful deinit, entry points that require initialization return
 * ::GAM_ERROR_DEINITIALIZED. A subsequent ::gamInit(0) is allowed and starts a new initialized session.
 *
 * ::gamModelGetVersion does not require initialization and remains usable after teardown.
 *
 * @return
 * ::GAM_SUCCESS
 */
GAMresult GAMAPI gamDeinit(void);

/**
 * @defgroup GAM_GPU Physical GPU enumeration
 *
 * After a successful ::gamInit, no physical GPU is registered until the caller creates one with ::gamGpuCreate. A
 * registered GPU may be destroyed with ::gamGpuDestroy or reset with ::gamGpuReset. ::gamGpuGetCount and ::gamGpuGet
 * enumerate the currently registered physical GPUs. A ::GAMgpu handle identifies one physical GPU, corresponding to a
 * single PCIe function, and must be treated as opaque.
 *
 * @{
 */

/**
 * Maximum number of physical GPUs this process may register. This is an OpenGAM policy cap, not a PCIe protocol limit.
 */
#define GAM_MAX_GPUS 16

/**
 * @brief Returns the number of registered physical GPUs.
 *
 * Writes the number of physical GPUs into \p *count. A prior successful ::gamInit is required. A null \p count is
 * rejected; on failure \p *count is not written. The count is 0 after initialization until a GPU is created, and may
 * also be 0 if every GPU has been destroyed while the library is still initialized.
 *
 * @param count Returns the number of registered GPUs. Must be non-null.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuGetCount(int* count);

/**
 * @brief Returns a handle for the physical GPU at \p ordinal.
 *
 * Writes a ::GAMgpu handle into \p *gpu. \p ordinal must be in the range 0 to count-1, where count is the value
 * returned by ::gamGpuGetCount at the time of the call. A prior successful ::gamInit is required. A null \p gpu, or
 * an out-of-range \p ordinal, returns ::GAM_ERROR_INVALID_VALUE. On failure \p *gpu is not written.
 *
 * The enumeration is dense among currently registered GPUs. Destroying a GPU may change which handle is returned for a
 * given \p ordinal. A handle remains valid until that GPU is destroyed or the library is deinitialized.
 *
 * @param gpu Returns the GPU handle. Must be non-null.
 * @param ordinal Index of the GPU to return, in the range 0 to count-1.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuGet(GAMgpu* gpu, int ordinal);

/**
 * @brief Creates a software GPU and returns its handle.
 *
 * Creates a software GPU at the lowest free registration slot and writes its ::GAMgpu handle into \p *gpu. A prior
 * successful ::gamInit is required. \p flags must be 0. Any other value returns ::GAM_ERROR_INVALID_VALUE, including
 * when the library is already initialized. A null \p gpu also returns ::GAM_ERROR_INVALID_VALUE. On failure \p *gpu is
 * not written.
 *
 * This is the only entry point that registers a GPU. Reaching ::GAM_MAX_GPUS registered GPUs returns
 * ::GAM_ERROR_INVALID_VALUE. An allocation failure returns ::GAM_ERROR_OUT_OF_MEMORY. Destroying every GPU is allowed;
 * the library stays initialized, the registered count may be 0, and a later call can create a GPU again. A second
 * successful ::gamInit does not create a GPU.
 *
 * @param gpu Returns the handle of the created GPU. Must be non-null.
 * @param flags Must be 0.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_OUT_OF_MEMORY,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED,
 * ::GAM_ERROR_UNKNOWN
 */
GAMresult GAMAPI gamGpuCreate(GAMgpu* gpu, int flags);

/**
 * @brief Destroys a registered physical GPU.
 *
 * Unregisters and destroys the GPU identified by \p gpu. The handle becomes invalid. A prior successful ::gamInit is
 * required. An invalid handle, including handle value 0, a handle that was never issued, or a handle that was already
 * destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * This call does not deinitialize the library. Remaining GPUs stay registered. ::gamDeinit destroys any GPUs that have
 * not already been destroyed.
 *
 * @param gpu Handle of the GPU to destroy.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuDestroy(GAMgpu gpu);

/**
 * @brief Resets the state of a registered physical GPU.
 *
 * Resets the GPU identified by \p gpu. The object and handle remain valid. A prior successful ::gamInit is required.
 * An invalid handle, including handle value 0, a handle that was never issued, or a handle that was already destroyed,
 * returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * This call resets command-processor, translation, and device-memory state owned by the GPU. It does not destroy the
 * GPU or change its handle.
 *
 * @todo Drain and free GPU-owned work through this entry point when the GPU model owns outstanding work.
 *
 * This call is not a substitute for ::gamGpuDestroy or ::gamDeinit.
 *
 * @param gpu Handle of the GPU to reset.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuReset(GAMgpu gpu);

/**
 * @brief Reads a read-only hardware attribute of a registered physical GPU.
 *
 * Writes the value of \p attribute for \p gpu into \p *value. Attribute values are fixed after the GPU is created. A
 * prior successful ::gamInit is required. A null \p value, or an unknown \p attribute, returns
 * ::GAM_ERROR_INVALID_VALUE. An invalid handle, including handle value 0, a handle that was never issued, or a handle
 * that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE. On failure \p *value is not written.
 *
 * @param value Returns the attribute value. Must be non-null.
 * @param attribute Hardware attribute to query.
 * @param gpu Handle of the GPU to query.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuGetAttribute(uint64_t* value, GAMgpuAttribute attribute, GAMgpu gpu);

/**
 * @brief Reads bytes from device physical memory on a registered GPU.
 *
 * Copies \p size bytes from physical address \p physAddr on \p gpu into \p dst. The call succeeds only when the entire
 * range `[physAddr, physAddr + size)` lies in the device physical address space `[0, memSize)`. A partial out-of-range
 * access is rejected in full: the call returns ::GAM_ERROR_INVALID_VALUE and does not modify \p dst or device memory.
 * The range check is `physAddr <= memSize && size <= memSize - physAddr` and does not compute `physAddr + size`.
 * Accesses may be unaligned and may cross a 4 KiB page boundary. Bytes that have not been written read as 0.
 *
 * A zero \p size succeeds when \p dst is non-null and \p physAddr is at most `memSize`, and does not access memory. A
 * null \p dst returns ::GAM_ERROR_INVALID_VALUE regardless of \p size.
 *
 * A prior successful ::gamInit is required. An invalid handle, including handle value 0, a handle that was never
 * issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * @param gpu Handle of the GPU to read.
 * @param physAddr Starting physical address.
 * @param dst Destination buffer. Must be non-null.
 * @param size Number of bytes to read.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuReadPhysicalMemory(GAMgpu gpu, uint64_t physAddr, void* dst, size_t size);

/**
 * @brief Writes bytes to device physical memory on a registered GPU.
 *
 * Copies \p size bytes from \p src into physical address \p physAddr on \p gpu. The call succeeds only when the entire
 * range `[physAddr, physAddr + size)` lies in the device physical address space `[0, memSize)`. A partial out-of-range
 * access is rejected in full: the call returns ::GAM_ERROR_INVALID_VALUE and does not modify device memory. The range
 * check is `physAddr <= memSize && size <= memSize - physAddr` and does not compute `physAddr + size`. Accesses may be
 * unaligned and may cross a 4 KiB page boundary.
 *
 * A zero \p size succeeds when \p src is non-null and \p physAddr is at most `memSize`, and does not access memory. A
 * null \p src returns ::GAM_ERROR_INVALID_VALUE regardless of \p size.
 *
 * A prior successful ::gamInit is required. An invalid handle, including handle value 0, a handle that was never
 * issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * @param gpu Handle of the GPU to write.
 * @param physAddr Starting physical address.
 * @param src Source buffer. Must be non-null.
 * @param size Number of bytes to write.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuWritePhysicalMemory(GAMgpu gpu, uint64_t physAddr, const void* src, size_t size);

/** @} */

/**
 * @defgroup GAM_MEMORY Virtual memory access
 *
 * Reads and writes through a GMMU address space. The model translates every page of the access with the same TLB and
 * page-table walk as ::gamMmuTranslate, then accesses device physical memory.
 *
 * @{
 */

/**
 * @brief Reads bytes from a virtual address range of a GMMU address space on a registered GPU.
 *
 * Copies \p size bytes from virtual address \p virtAddr in address space \p asid of \p gpu into \p dst. Every page of
 * the range is translated first, under the same rules as ::gamMmuTranslate, including TLB fills. Bytes are copied only
 * when every page translates and every translated byte lies in device memory. Otherwise the call returns
 * ::GAM_ERROR_NOT_MAPPED and does not modify \p dst. Accesses may be unaligned and may cross page boundaries; each page
 * is translated separately, so adjacent virtual pages may map to unrelated physical pages.
 *
 * \p asid must be in the range 0 through ::GAM_GPU_ATTRIBUTE_ADDRESS_SPACE_COUNT minus 1. The range
 * `[virtAddr, virtAddr + size)` must lie in `[0, 2^GAM_VIRTUAL_ADDRESS_BITS)`; the check does not compute
 * `virtAddr + size`. A zero \p size succeeds without translating when \p dst is non-null and \p asid and \p virtAddr
 * are valid. A null \p dst returns ::GAM_ERROR_INVALID_VALUE regardless of \p size.
 *
 * A prior successful ::gamInit is required. An invalid handle, including handle value 0, a handle that was never
 * issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * @todo Report translation failures through a fault model when one is defined. Only 4 KiB pages are supported, and
 * no permission checks are applied.
 *
 * @param gpu Handle of the GPU to read.
 * @param asid Address-space slot that translates \p virtAddr.
 * @param virtAddr Starting virtual address.
 * @param dst Destination buffer. Must be non-null.
 * @param size Number of bytes to read.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_OUT_OF_MEMORY,
 * ::GAM_ERROR_NOT_MAPPED,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuReadMemory(GAMgpu gpu, int asid, uint64_t virtAddr, void* dst, size_t size);

/**
 * @brief Writes bytes to a virtual address range of a GMMU address space on a registered GPU.
 *
 * Copies \p size bytes from \p src into virtual address \p virtAddr in address space \p asid of \p gpu. Every page of
 * the range is translated first, under the same rules as ::gamMmuTranslate, including TLB fills. Bytes are written
 * only when every page translates and every translated byte lies in device memory. Otherwise the call returns
 * ::GAM_ERROR_NOT_MAPPED and does not modify device memory. Accesses may be unaligned and may cross page boundaries.
 * The written bytes do not invalidate the TLB, even when they overwrite page-table entries.
 *
 * \p asid must be in the range 0 through ::GAM_GPU_ATTRIBUTE_ADDRESS_SPACE_COUNT minus 1. The range
 * `[virtAddr, virtAddr + size)` must lie in `[0, 2^GAM_VIRTUAL_ADDRESS_BITS)`; the check does not compute
 * `virtAddr + size`. A zero \p size succeeds without translating when \p src is non-null and \p asid and \p virtAddr
 * are valid. A null \p src returns ::GAM_ERROR_INVALID_VALUE regardless of \p size.
 *
 * A prior successful ::gamInit is required. An invalid handle, including handle value 0, a handle that was never
 * issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * @todo Report translation failures through a fault model when one is defined. Only 4 KiB pages are supported, and
 * no permission checks are applied.
 *
 * @param gpu Handle of the GPU to write.
 * @param asid Address-space slot that translates \p virtAddr.
 * @param virtAddr Starting virtual address.
 * @param src Source buffer. Must be non-null.
 * @param size Number of bytes to write.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_OUT_OF_MEMORY,
 * ::GAM_ERROR_NOT_MAPPED,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuWriteMemory(GAMgpu gpu, int asid, uint64_t virtAddr, const void* src, size_t size);

/** @} */

/**
 * @defgroup GAM_MMU GMMU address spaces and TLB
 *
 * Each GPU has ::GAM_GPU_ATTRIBUTE_ADDRESS_SPACE_COUNT address-space slots, each with one page-table root, and one
 * shared ASID-tagged TLB. The TLB is not coherent with device memory: after software rewrites a PDE or PTE that may
 * already be cached, it must call ::gamMmuInvalidatePage or ::gamMmuInvalidateAsid, or a later translation may return
 * the earlier result. ::gamGpuReset clears the TLB and every root.
 *
 * @{
 */

/**
 * @brief Programs the page-table root of a GMMU address space on a registered GPU.
 *
 * Sets the root of address space \p asid of \p gpu to \p rootPhysAddr, then invalidates every TLB entry of \p asid,
 * even when the root is unchanged. \p rootPhysAddr must be a multiple of ::GAM_PAGE_SIZE. As with a root register, the
 * call does not check that the root lies in device memory; a translation through a root outside device memory returns
 * ::GAM_ERROR_NOT_MAPPED. On failure the root and the TLB are not changed.
 *
 * A prior successful ::gamInit is required. An invalid handle, including handle value 0, a handle that was never
 * issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * @param gpu Handle of the GPU.
 * @param asid Address-space slot, 0 through ::GAM_GPU_ATTRIBUTE_ADDRESS_SPACE_COUNT minus 1.
 * @param rootPhysAddr Page-aligned physical address of the level 0 table page.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamMmuSetPageTableRoot(GAMgpu gpu, int asid, uint64_t rootPhysAddr);

/**
 * @brief Translates a virtual address of a GMMU address space on a registered GPU.
 *
 * Looks up the page of \p virtAddr in the TLB for \p asid. On a miss, walks the page tables from the root of \p asid
 * and fills the TLB. Writes the leaf physical address plus the page offset into \p *physAddr. The call returns
 * ::GAM_ERROR_NOT_MAPPED when \p asid has no root, when the valid bit of any PDE or PTE on the walk is clear, or when a
 * table entry on the walk lies outside device memory. The leaf physical address itself is not checked against device
 * memory. On failure \p *physAddr is not written.
 *
 * A null \p physAddr, an out-of-range \p asid, or a \p virtAddr with any bit at or above ::GAM_VIRTUAL_ADDRESS_BITS
 * set returns ::GAM_ERROR_INVALID_VALUE. A prior successful ::gamInit is required. An invalid handle, including handle
 * value 0, a handle that was never issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * @param physAddr Returns the translated physical address. Must be non-null.
 * @param gpu Handle of the GPU.
 * @param asid Address-space slot, 0 through ::GAM_GPU_ATTRIBUTE_ADDRESS_SPACE_COUNT minus 1.
 * @param virtAddr Virtual address to translate.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_NOT_MAPPED,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamMmuTranslate(uint64_t* physAddr, GAMgpu gpu, int asid, uint64_t virtAddr);

/**
 * @brief Invalidates every TLB entry of a GMMU address space on a registered GPU.
 *
 * Drops every cached translation of \p asid on \p gpu. The page-table root and device memory are not changed, and
 * entries of other address spaces remain cached.
 *
 * An out-of-range \p asid returns ::GAM_ERROR_INVALID_VALUE. A prior successful ::gamInit is required. An invalid
 * handle, including handle value 0, a handle that was never issued, or a handle that was already destroyed, returns
 * ::GAM_ERROR_INVALID_HANDLE.
 *
 * @param gpu Handle of the GPU.
 * @param asid Address-space slot, 0 through ::GAM_GPU_ATTRIBUTE_ADDRESS_SPACE_COUNT minus 1.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamMmuInvalidateAsid(GAMgpu gpu, int asid);

/**
 * @brief Invalidates the TLB entry of one page of a GMMU address space on a registered GPU.
 *
 * Drops the cached translation of the ::GAM_PAGE_SIZE page that contains \p virtAddr in \p asid on \p gpu, if one is
 * cached. The page-table root and device memory are not changed, and other cached pages remain cached.
 *
 * An out-of-range \p asid, or a \p virtAddr with any bit at or above ::GAM_VIRTUAL_ADDRESS_BITS set, returns
 * ::GAM_ERROR_INVALID_VALUE. A prior successful ::gamInit is required. An invalid handle, including handle value 0, a
 * handle that was never issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * @param gpu Handle of the GPU.
 * @param asid Address-space slot, 0 through ::GAM_GPU_ATTRIBUTE_ADDRESS_SPACE_COUNT minus 1.
 * @param virtAddr Any virtual address in the page to invalidate.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamMmuInvalidatePage(GAMgpu gpu, int asid, uint64_t virtAddr);

/** @} */

#if defined(__GNUC__) && defined(GAM_BUILD_LIBRARY)
#pragma GCC visibility pop
#endif

#ifdef __cplusplus
}
#endif

#endif /* __opengam_h__ */
