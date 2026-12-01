/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file opengam_typedefs.h
 * @brief Function-pointer types for loading the OpenGAM C ABI dynamically.
 *
 * Include this header when the caller obtains entry points at run time (for example with `dlopen` and `dlsym`) rather
 * than linking `libopengam.so` or `libopengam.dylib` directly:
 *
 *     #include <opengam_typedefs.h>
 *
 * `opengam.h` remains the declaration of the linkable C API. This header includes it, then defines a function-pointer
 * type for each public entry point. Each type is named `PFN_<function>_v<version>`, where <version> is the packed
 * OpenGAM model version that introduced that signature (`1000 * major + 10 * minor`). The unversioned `PFN_<function>`
 * macro always aliases the latest type. For OpenGAM 0.1, that packed version is 10, so ::gamModelGetVersion is
 * `PFN_gamModelGetVersion_v10`.
 *
 * When a new public function is added, declare it in `opengam.h`, export it from `opengam.def` and
 * `opengam_macos.exports`, and add both the versioned typedef and the latest-version macro here in the same change.
 */

#ifndef __opengam_typedefs_h__
#define __opengam_typedefs_h__

#include <opengam.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @def PFN_gamModelGetVersion
 * @brief Latest function-pointer type for ::gamModelGetVersion.
 */
#define PFN_gamModelGetVersion PFN_gamModelGetVersion_v10

/**
 * @brief Function pointer for ::gamModelGetVersion, introduced in OpenGAM 0.1.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it writes the packed model version
 * to `*version` and returns ::GAM_SUCCESS, or ::GAM_ERROR_INVALID_VALUE when \p version is null.
 */
typedef GAMresult GAMAPI (*PFN_gamModelGetVersion_v10)(int* version);

/**
 * @def PFN_gamInit
 * @brief Latest function-pointer type for ::gamInit.
 */
#define PFN_gamInit PFN_gamInit_v10

/**
 * @brief Function pointer for ::gamInit, introduced in OpenGAM 0.1.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: \p flags must be 0, a successful
 * call is idempotent, and the function returns ::GAM_SUCCESS, ::GAM_ERROR_INVALID_VALUE, or ::GAM_ERROR_UNKNOWN.
 */
typedef GAMresult GAMAPI (*PFN_gamInit_v10)(int flags);

/**
 * @def PFN_gamDeinit
 * @brief Latest function-pointer type for ::gamDeinit.
 */
#define PFN_gamDeinit PFN_gamDeinit_v10

/**
 * @brief Function pointer for ::gamDeinit, introduced in OpenGAM 0.1.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: a successful call is idempotent
 * and returns ::GAM_SUCCESS.
 */
typedef GAMresult GAMAPI (*PFN_gamDeinit_v10)(void);

/**
 * @def PFN_gamGpuGetCount
 * @brief Latest function-pointer type for ::gamGpuGetCount.
 */
#define PFN_gamGpuGetCount PFN_gamGpuGetCount_v10

/**
 * @brief Function pointer for ::gamGpuGetCount, introduced in OpenGAM 0.1.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it writes the registered GPU count
 * to `*count` after a successful ::gamInit, and returns ::GAM_ERROR_INVALID_VALUE when \p count is null.
 */
typedef GAMresult GAMAPI (*PFN_gamGpuGetCount_v10)(int* count);

/**
 * @def PFN_gamGpuGet
 * @brief Latest function-pointer type for ::gamGpuGet.
 */
#define PFN_gamGpuGet PFN_gamGpuGet_v10

/**
 * @brief Function pointer for ::gamGpuGet, introduced in OpenGAM 0.1.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it writes a ::GAMgpu handle to
 * `*gpu` for a valid \p ordinal after a successful ::gamInit, and returns ::GAM_ERROR_INVALID_VALUE when \p gpu is
 * null or \p ordinal is out of range.
 */
typedef GAMresult GAMAPI (*PFN_gamGpuGet_v10)(GAMgpu* gpu, int ordinal);

/**
 * @def PFN_gamGpuCreate
 * @brief Latest function-pointer type for ::gamGpuCreate.
 */
#define PFN_gamGpuCreate PFN_gamGpuCreate_v10

/**
 * @brief Function pointer for ::gamGpuCreate, introduced in OpenGAM 0.1.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: \p flags must be 0, a prior
 * successful ::gamInit is required, a null \p gpu is rejected, and on failure \p *gpu is not written.
 */
typedef GAMresult GAMAPI (*PFN_gamGpuCreate_v10)(GAMgpu* gpu, int flags);

/**
 * @def PFN_gamGpuDestroy
 * @brief Latest function-pointer type for ::gamGpuDestroy.
 */
#define PFN_gamGpuDestroy PFN_gamGpuDestroy_v10

/**
 * @brief Function pointer for ::gamGpuDestroy, introduced in OpenGAM 0.1.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it destroys the GPU identified by
 * \p gpu after a successful ::gamInit, and returns ::GAM_ERROR_INVALID_VALUE when the handle is invalid.
 */
typedef GAMresult GAMAPI (*PFN_gamGpuDestroy_v10)(GAMgpu gpu);

/**
 * @def PFN_gamGpuReset
 * @brief Latest function-pointer type for ::gamGpuReset.
 */
#define PFN_gamGpuReset PFN_gamGpuReset_v10

/**
 * @brief Function pointer for ::gamGpuReset, introduced in OpenGAM 0.1.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it resets the GPU identified by
 * \p gpu after a successful ::gamInit, and returns ::GAM_ERROR_INVALID_VALUE when the handle is invalid.
 */
typedef GAMresult GAMAPI (*PFN_gamGpuReset_v10)(GAMgpu gpu);

/**
 * @def PFN_gamGpuGetAttribute
 * @brief Latest function-pointer type for ::gamGpuGetAttribute.
 */
#define PFN_gamGpuGetAttribute PFN_gamGpuGetAttribute_v20

/**
 * @brief Function pointer for ::gamGpuGetAttribute, introduced in OpenGAM 0.2.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it writes the value of
 * \p attribute for \p gpu into \p *value after a successful ::gamInit, and returns ::GAM_ERROR_INVALID_VALUE when
 * \p value is null or \p attribute is unknown.
 */
typedef GAMresult GAMAPI (*PFN_gamGpuGetAttribute_v20)(uint64_t* value, GAMgpuAttribute attribute, GAMgpu gpu);

/**
 * @def PFN_gamGpuReadPhysicalMemory
 * @brief Latest function-pointer type for ::gamGpuReadPhysicalMemory.
 */
#define PFN_gamGpuReadPhysicalMemory PFN_gamGpuReadPhysicalMemory_v20

/**
 * @brief Function pointer for ::gamGpuReadPhysicalMemory, introduced in OpenGAM 0.2.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it copies \p size bytes from
 * physical address \p physAddr on \p gpu into \p dst after a successful ::gamInit.
 */
typedef GAMresult GAMAPI (*PFN_gamGpuReadPhysicalMemory_v20)(GAMgpu gpu, uint64_t physAddr, void* dst, size_t size);

/**
 * @def PFN_gamGpuWritePhysicalMemory
 * @brief Latest function-pointer type for ::gamGpuWritePhysicalMemory.
 */
#define PFN_gamGpuWritePhysicalMemory PFN_gamGpuWritePhysicalMemory_v20

/**
 * @brief Function pointer for ::gamGpuWritePhysicalMemory, introduced in OpenGAM 0.2.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it copies \p size bytes from
 * \p src into physical address \p physAddr on \p gpu after a successful ::gamInit.
 */
typedef GAMresult GAMAPI (*PFN_gamGpuWritePhysicalMemory_v20)(GAMgpu      gpu,
                                                              uint64_t    physAddr,
                                                              const void* src,
                                                              size_t      size);

/**
 * @def PFN_gamGpuReadMemory
 * @brief Latest function-pointer type for ::gamGpuReadMemory.
 */
#define PFN_gamGpuReadMemory PFN_gamGpuReadMemory_v20

/**
 * @brief Function pointer for ::gamGpuReadMemory, introduced in OpenGAM 0.2.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it copies \p size bytes from virtual
 * address \p virtAddr in address space \p asid of \p gpu into
 * \p dst after every page of the range translates.
 */
typedef GAMresult GAMAPI (*PFN_gamGpuReadMemory_v20)(GAMgpu gpu, int asid, uint64_t virtAddr, void* dst, size_t size);

/**
 * @def PFN_gamGpuWriteMemory
 * @brief Latest function-pointer type for ::gamGpuWriteMemory.
 */
#define PFN_gamGpuWriteMemory PFN_gamGpuWriteMemory_v20

/**
 * @brief Function pointer for ::gamGpuWriteMemory, introduced in OpenGAM 0.2.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it copies \p size bytes from \p src
 * into virtual address \p virtAddr in address space \p asid of
 * \p gpu after every page of the range translates.
 */
typedef GAMresult GAMAPI (
    *PFN_gamGpuWriteMemory_v20)(GAMgpu gpu, int asid, uint64_t virtAddr, const void* src, size_t size);

/**
 * @def PFN_gamMmuSetPageTableRoot
 * @brief Latest function-pointer type for ::gamMmuSetPageTableRoot.
 */
#define PFN_gamMmuSetPageTableRoot PFN_gamMmuSetPageTableRoot_v20

/**
 * @brief Function pointer for ::gamMmuSetPageTableRoot, introduced in OpenGAM 0.2.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it programs the page-aligned root of
 * address space \p asid of \p gpu and invalidates the TLB entries of \p asid.
 */
typedef GAMresult GAMAPI (*PFN_gamMmuSetPageTableRoot_v20)(GAMgpu gpu, int asid, uint64_t rootPhysAddr);

/**
 * @def PFN_gamMmuTranslate
 * @brief Latest function-pointer type for ::gamMmuTranslate.
 */
#define PFN_gamMmuTranslate PFN_gamMmuTranslate_v20

/**
 * @brief Function pointer for ::gamMmuTranslate, introduced in OpenGAM 0.2.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it translates \p virtAddr in address
 * space \p asid of \p gpu and writes the physical address into \p *physAddr.
 */
typedef GAMresult GAMAPI (*PFN_gamMmuTranslate_v20)(uint64_t* physAddr, GAMgpu gpu, int asid, uint64_t virtAddr);

/**
 * @def PFN_gamMmuInvalidateAsid
 * @brief Latest function-pointer type for ::gamMmuInvalidateAsid.
 */
#define PFN_gamMmuInvalidateAsid PFN_gamMmuInvalidateAsid_v20

/**
 * @brief Function pointer for ::gamMmuInvalidateAsid, introduced in OpenGAM 0.2.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it invalidates every TLB entry of
 * address space \p asid of \p gpu.
 */
typedef GAMresult GAMAPI (*PFN_gamMmuInvalidateAsid_v20)(GAMgpu gpu, int asid);

/**
 * @def PFN_gamMmuInvalidatePage
 * @brief Latest function-pointer type for ::gamMmuInvalidatePage.
 */
#define PFN_gamMmuInvalidatePage PFN_gamMmuInvalidatePage_v20

/**
 * @brief Function pointer for ::gamMmuInvalidatePage, introduced in OpenGAM 0.2.
 *
 * The pointed-to function has the same contract as the declaration in `opengam.h`: it invalidates the TLB entry of the
 * page that contains \p virtAddr in address space
 * \p asid of \p gpu.
 */
typedef GAMresult GAMAPI (*PFN_gamMmuInvalidatePage_v20)(GAMgpu gpu, int asid, uint64_t virtAddr);

#ifdef __cplusplus
}
#endif

#endif /* __opengam_typedefs_h__ */
