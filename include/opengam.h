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
 * ::gamGpuWritePhysicalMemory, ::gamGpuReadRegister, ::gamGpuWriteRegister, ::gamGpuReadBar,
 * ::gamGpuWriteBar, ::gamGpuSetSystemMemoryInterface, and ::gamGpuSetBarBusAddress. Register offsets and fields are
 * declared in `opengam_registers.h`, which this header does not include. Additional functions will be added to this
 * header without changing the meaning of existing symbols, result codes, or version encoding. New public functions must
 * also be added to `opengam.def`, to `opengam_macos.exports`, and to the function-pointer types in
 * `opengam_typedefs.h`.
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
#define GAM_MODEL_VERSION_MINOR 3

/**
 * Packed compile-time version: (1000 * ::GAM_MODEL_VERSION_MAJOR + 10 * ::GAM_MODEL_VERSION_MINOR).
 *
 * A program may compare this macro with the value returned by ::gamModelGetVersion to detect a header/library mismatch.
 */
#define GAM_MODEL_VERSION ((GAM_MODEL_VERSION_MAJOR * 1000) + (GAM_MODEL_VERSION_MINOR * 10))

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
     * ::gamGpuGet, a ::gamGpuCreate call when ::GAM_MAX_GPUS GPUs are already registered, a BAR binding that
     * cannot be committed, and a BAR offset range that lies outside the BAR size.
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
     * This indicates that a resource is not mapped. ::gamGpuReadBar and ::gamGpuWriteBar return this code when a
     * page of the access does not translate, because the valid bit of a page-table entry is clear or a page-table
     * entry lies outside device memory, or when a translated byte lies outside device memory.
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
     * An instruction accessed an illegal address. Instruction execution returns this code when a shared-memory
     * access lies outside the shared memory of the executing thread block, when it names another cluster rank
     * outside a cluster launch, or when a remote access names an offset beyond the largest shared-memory capacity.
     */
    GAM_ERROR_ILLEGAL_ADDRESS = 700,

    /**
     * The instruction is illegal. Instruction execution returns this code when BRA.DIV names a lane-mask uniform
     * register index from 80 through 254.
     */
    GAM_ERROR_ILLEGAL_INSTRUCTION = 715,

    /**
     * An instruction accessed a misaligned address. Instruction execution returns this code when the address of a
     * load, store, or atomic access is not a multiple of the access width.
     */
    GAM_ERROR_MISALIGNED_ADDRESS = 716,

    /**
     * An exception occurred during execution. Instruction execution returns this code when a thread block accesses
     * the shared memory of a cluster member that does not exist or has exited, or accesses beyond the shared memory
     * of another cluster member.
     */
    GAM_ERROR_LAUNCH_FAILED = 719,

    /**
     * The attempted operation is not permitted. ::gamGpuWriteBar returns this code when a page of the access is
     * mapped read-only, and a runlist doorbell write through ::gamGpuWriteRegister returns it when the serviced
     * channel writes to a read-only page. Reads of a read-only page succeed.
     */
    GAM_ERROR_NOT_PERMITTED = 800,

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
 * @brief BAR memory window selected by ::gamGpuReadBar and ::gamGpuWriteBar.
 *
 * In C++ this enumeration has a fixed 32-bit underlying type, so a value that does not name a published BAR is still a
 * defined input. ::gamGpuReadBar and ::gamGpuWriteBar return ::GAM_ERROR_INVALID_VALUE for such a value.
 */
#if defined(__cplusplus)
enum GAMbar_enum : uint32_t
#else
enum GAMbar_enum
#endif
{
    /** BAR1 memory window. */
    GAM_BAR_1 = 1,

    /** BAR2 memory window. */
    GAM_BAR_2 = 2
};
typedef enum GAMbar_enum GAMbar;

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

    /* Identifier 2 is reserved. It is not a queryable attribute. */

    /** Size in bytes of the BAR1 memory window. */
    GAM_GPU_ATTRIBUTE_BAR1_SIZE = 3,

    /** Size in bytes of the BAR2 memory window. */
    GAM_GPU_ATTRIBUTE_BAR2_SIZE = 4,

    /**
     * Exclusive upper bound of published attribute identifiers. This value is not itself a queryable attribute.
     */
    GAM_GPU_ATTRIBUTE_MAX = 5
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
 * This call first restores every register to its reset value, which returns BAR1 and BAR2 to physical mode, then
 * resets command-processor, translation, and device-memory state owned by the GPU. It does not destroy the GPU or
 * change its handle.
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

/**
 * @brief Reads a 32-bit register of a registered GPU.
 *
 * Writes the value of the register at byte offset \p offset in the register space of \p gpu into \p *value. Offsets
 * and fields are declared in `opengam_registers.h`. The register space is 16 MiB, offsets 0 through 0xFFFFFC. Reserved
 * bits read as 0.
 *
 * A null \p value, an \p offset that is not a multiple of 4, an \p offset at or above 16 MiB, or an \p offset that
 * does not name a register returns ::GAM_ERROR_INVALID_VALUE. On failure \p *value is not written.
 *
 * A prior successful ::gamInit is required. An invalid handle, including handle value 0, a handle that was never
 * issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * @param gpu Handle of the GPU to read.
 * @param offset Byte offset of the register in the register space.
 * @param value Returns the register value. Must be non-null.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuReadRegister(GAMgpu gpu, uint32_t offset, uint32_t* value);

/**
 * @brief Writes a 32-bit register of a registered GPU.
 *
 * Writes \p value to the register at byte offset \p offset in the register space of \p gpu. Offsets and fields are
 * declared in `opengam_registers.h`. The register space is 16 MiB, offsets 0 through 0xFFFFFC. Reserved bits of
 * \p value are ignored. Every effect of the write completes before the call returns.
 *
 * An \p offset that is not a multiple of 4, an \p offset at or above 16 MiB, an \p offset that does not name a
 * register, or an \p offset that names a read-only register returns ::GAM_ERROR_INVALID_VALUE. On failure no register
 * changes.
 *
 * A write to the runlist doorbell services the selected channel before the call returns. When the channel fails, the
 * call returns the channel error and the channel stops at the failing GPFIFO entry. A push-buffer read whose page does
 * not translate returns ::GAM_ERROR_NOT_MAPPED, and a semaphore release to a read-only page returns
 * ::GAM_ERROR_NOT_PERMITTED.
 *
 * A prior successful ::gamInit is required. An invalid handle, including handle value 0, a handle that was never
 * issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * @param gpu Handle of the GPU to write.
 * @param offset Byte offset of the register in the register space.
 * @param value Value to write.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_NOT_MAPPED,
 * ::GAM_ERROR_NOT_PERMITTED,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuWriteRegister(GAMgpu gpu, uint32_t offset, uint32_t value);

/**
 * @brief Reads bytes from a BAR memory window of a registered GPU.
 *
 * Copies \p size bytes from BAR offset \p offset into \p dst. Software first commits a BAR bind by writing the low word
 * and then the high word of ::GAM_REG_FUNC_BAR1_BIND_LO / ::GAM_REG_FUNC_BAR1_BIND_HI or the BAR2 pair in
 * `opengam_registers.h`. In virtual mode the offset is a virtual address in the address space of the bound instance
 * block. In physical mode the offset is a physical address in the committed TARGET aperture.
 *
 * Every page of a virtual-mode range is translated from the committed page directory base before any byte is copied.
 * Bytes are copied only when every page translates. Otherwise the call returns ::GAM_ERROR_NOT_MAPPED and does not
 * modify \p dst. A page mapped read-only can be read. Translations may be cached; after a page-table change, software
 * invalidates through the MMU registers before the change is guaranteed to be seen. Accesses may be unaligned and may
 * cross page boundaries; each page is translated separately.
 *
 * The range `[offset, offset + size)` must lie in the BAR size reported by ::gamGpuGetAttribute. A zero \p size
 * succeeds without accessing memory when \p dst is non-null and \p offset is within the BAR size. A null \p dst, or a
 * \p bar that is not ::GAM_BAR_1 or ::GAM_BAR_2, returns ::GAM_ERROR_INVALID_VALUE regardless of \p size.
 *
 * A prior successful ::gamInit is required. An invalid handle, including handle value 0, a handle that was never
 * issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * Only 4 KiB pages are supported. Only
 * the read-only page attribute is enforced; privilege, atomic, caching, and memory-kind attributes are not checked.
 *
 * @param gpu Handle of the GPU to read.
 * @param bar BAR memory window to read.
 * @param offset Starting offset in the selected BAR window.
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
GAMresult GAMAPI gamGpuReadBar(GAMgpu gpu, GAMbar bar, uint64_t offset, void* dst, size_t size);

/**
 * @brief Writes bytes to a BAR memory window of a registered GPU.
 *
 * Copies \p size bytes from \p src into BAR offset \p offset. Bind mode, translation, range, zero-size, and
 * null-pointer rules are the same as for ::gamGpuReadBar, with \p src in place of \p dst.
 *
 * In virtual mode every page of the range must also permit a write. When any page is mapped read-only, the call
 * returns ::GAM_ERROR_NOT_PERMITTED and writes no byte, including bytes of earlier writable pages in the range.
 *
 * A prior successful ::gamInit is required. An invalid handle, including handle value 0, a handle that was never
 * issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE.
 *
 * Only 4 KiB pages are supported. Only
 * the read-only page attribute is enforced; privilege, atomic, caching, and memory-kind attributes are not checked.
 *
 * @param gpu Handle of the GPU to write.
 * @param bar BAR memory window to write.
 * @param offset Starting offset in the selected BAR window.
 * @param src Source buffer. Must be non-null.
 * @param size Number of bytes to write.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_OUT_OF_MEMORY,
 * ::GAM_ERROR_NOT_MAPPED,
 * ::GAM_ERROR_NOT_PERMITTED,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuWriteBar(GAMgpu gpu, GAMbar bar, uint64_t offset, const void* src, size_t size);

/**
 * @def GAM_SYSTEM_MEMORY_ACCESS_NONCOHERENT
 * @brief Attribute bit of one system-memory request that selected non-coherent system memory.
 *
 * OpenGAM sets this bit in the `accessFlags` argument of a system-memory callback when the aperture that selected the
 * request is non-coherent system memory. Coherent system-memory requests pass `accessFlags` 0.
 */
#define GAM_SYSTEM_MEMORY_ACCESS_NONCOHERENT 0x1U

/**
 * @brief Reads bytes from a system-memory bus address.
 *
 * Copies \p size bytes at bus address \p busAddr into \p dst. Return ::GAM_SUCCESS only when every byte was read.
 * OpenGAM calls this from the thread that entered the library, while holding the fabric lock and the per-GPU lock, and
 * only for bus addresses that do not hit an enabled BAR window on the process PCI fabric. \p size is greater than 0,
 * the request does not cross a 4 KiB bus-address boundary, and \p accessFlags is 0 or
 * ::GAM_SYSTEM_MEMORY_ACCESS_NONCOHERENT. The callback must not call any OpenGAM function.
 *
 * @param userData Value from ::GAMsystemMemoryInterface::userData.
 * @param busAddr Starting system-memory bus address.
 * @param dst Destination buffer. Must be non-null.
 * @param size Number of bytes to read. Greater than 0 and within one 4 KiB bus-address page.
 * @param accessFlags 0 or ::GAM_SYSTEM_MEMORY_ACCESS_NONCOHERENT.
 *
 * @return
 * ::GAM_SUCCESS on a complete read; any other ::GAMresult is treated as a bus failure.
 */
typedef GAMresult(
    GAMAPI* GAMsystemMemoryReadFn)(void* userData, uint64_t busAddr, void* dst, size_t size, uint32_t accessFlags);

/**
 * @brief Writes bytes to a system-memory bus address.
 *
 * Copies \p size bytes from \p src to bus address \p busAddr. Return ::GAM_SUCCESS only when every byte was written.
 * The calling-thread, lock, size, boundary, accessFlags, and re-entrancy rules are the same as for
 * ::GAMsystemMemoryReadFn.
 *
 * @param userData Value from ::GAMsystemMemoryInterface::userData.
 * @param busAddr Starting system-memory bus address.
 * @param src Source buffer. Must be non-null.
 * @param size Number of bytes to write. Greater than 0 and within one 4 KiB bus-address page.
 * @param accessFlags 0 or ::GAM_SYSTEM_MEMORY_ACCESS_NONCOHERENT.
 *
 * @return
 * ::GAM_SUCCESS on a complete write; any other ::GAMresult is treated as a bus failure.
 */
typedef GAMresult(GAMAPI* GAMsystemMemoryWriteFn)(void*       userData,
                                                  uint64_t    busAddr,
                                                  const void* src,
                                                  size_t      size,
                                                  uint32_t    accessFlags);

/**
 * @brief Embedder callbacks for the system-memory bus of one GPU.
 *
 * OpenGAM copies the structure by value. \p userData is passed back unchanged. There is no interface that registers
 * host memory regions: mapping bus addresses to host memory belongs to the embedder.
 */
typedef struct GAMsystemMemoryInterface
{
    /** Reads system memory. Must be non-null when the structure is used to connect a port. */
    GAMsystemMemoryReadFn read;

    /** Writes system memory. Must be non-null when the structure is used to connect a port. */
    GAMsystemMemoryWriteFn write;

    /** Opaque embedder pointer returned to the callbacks. */
    void* userData;
} GAMsystemMemoryInterface;

/**
 * @brief Connects or disconnects the system-memory bus of a registered GPU.
 *
 * When \p systemMemoryInterface is non-null, OpenGAM copies the structure and uses it for later system-memory accesses
 * on \p gpu. When \p systemMemoryInterface is null, the bus is disconnected. \p flags must be 0.
 *
 * A null \p read or \p write in a non-null structure, a non-zero \p flags, an invalid handle, or a missing prior
 * ::gamInit returns ::GAM_ERROR_INVALID_VALUE and does not change any already connected port. ::gamGpuReset keeps the
 * port; ::gamGpuDestroy drops it.
 *
 * @param gpu Handle of the GPU whose system-memory bus to configure.
 * @param systemMemoryInterface Interface to connect, or null to disconnect.
 * @param flags Must be 0.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuSetSystemMemoryInterface(GAMgpu                          gpu,
                                                const GAMsystemMemoryInterface* systemMemoryInterface,
                                                int                             flags);

/**
 * @brief Records the bus address of a BAR memory window of a registered GPU.
 *
 * Programs the bus base at which the selected BAR memory window of \p gpu is reachable on the system-memory bus.
 * A \p busAddr of 0 disables the window so it does not participate in fabric routing. A non-zero \p busAddr must be
 * aligned to the BAR size reported by ::gamGpuGetAttribute for that BAR, must not wrap when adding the BAR size, and
 * must not overlap another enabled BAR window in the process. ::gamGpuReset does not clear the bus base.
 * ::gamGpuDestroy removes the window.
 *
 * A prior successful ::gamInit is required. An invalid handle, including handle value 0, a handle that was never
 * issued, or a handle that was already destroyed, returns ::GAM_ERROR_INVALID_HANDLE. An unknown \p bar value returns
 * ::GAM_ERROR_INVALID_VALUE.
 *
 * @param gpu Handle of the GPU whose BAR bus address to set.
 * @param bar BAR memory window to program. Must be ::GAM_BAR_1 or ::GAM_BAR_2.
 * @param busAddr Bus base address, or 0 to disable the window.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_INVALID_HANDLE,
 * ::GAM_ERROR_NOT_INITIALIZED,
 * ::GAM_ERROR_DEINITIALIZED
 */
GAMresult GAMAPI gamGpuSetBarBusAddress(GAMgpu gpu, GAMbar bar, uint64_t busAddr);

/** @} */

#if defined(__GNUC__) && defined(GAM_BUILD_LIBRARY)
#pragma GCC visibility pop
#endif

#ifdef __cplusplus
}
#endif

#endif /* __opengam_h__ */
