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
 * GAMAPI gamModelGetVersion(int* version)`.
 *
 * The currently published entry points are ::gamInit, ::gamDeinit, ::gamModelGetVersion, ::gamGpuGetCount, and
 * ::gamGpuGet. Additional functions will be added to this header without changing the meaning of existing symbols,
 * result codes, or version encoding. New public functions must also be added to `opengam.def`, to
 * `opengam_macos.exports`, and to the function-pointer types in `opengam_typedefs.h`.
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
 * minor). For example, OpenGAM 0.1 is 10 and OpenGAM 0.2 would be 20.
 *
 * @{
 */

/** Compile-time major version of this header and library. */
#define GAM_MODEL_VERSION_MAJOR 0

/** Compile-time minor version of this header and library. */
#define GAM_MODEL_VERSION_MINOR 1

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
     * null, a non-zero flags value passed to ::gamInit or ::gamDeinit, and an out-of-range ordinal passed to
     * ::gamGpuGet.
     */
    GAM_ERROR_INVALID_VALUE = 1,

    /**
     * The call could not allocate the memory it needed. ::gamInit returns this code when the default GPU cannot be
     * created, and the library is left uninitialized.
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
     * An unexpected internal failure occurred. ::gamInit returns this code when process-exit teardown cannot be
     * registered, and the library is left uninitialized.
     */
    GAM_ERROR_UNKNOWN = 999
} GAMresult;

/**
 * @brief Returns the OpenGAM model version.
 *
 * Writes the version number of the loaded OpenGAM library into \p *version. The version is encoded as (1000 * major +
 * 10 * minor). For example, OpenGAM 0.1 is 10.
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
 * Loads process settings, applies the log output destination, and registers one default software GPU. \p flags must be
 * 0. Any other value returns ::GAM_ERROR_INVALID_VALUE, including when the library is already initialized.
 *
 * The call is idempotent: a second successful call returns ::GAM_SUCCESS and does not reload settings or create
 * another GPU. After ::gamDeinit, a later call with \p flags 0 starts a new initialized session.
 *
 * ::gamModelGetVersion does not require this call and remains usable before initialization and after teardown.
 *
 * @param flags Must be 0.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE,
 * ::GAM_ERROR_OUT_OF_MEMORY,
 * ::GAM_ERROR_UNKNOWN
 */
GAMresult GAMAPI gamInit(int flags);

/**
 * @brief Deinitializes the OpenGAM library.
 *
 * Destroys registered GPUs and tears down process settings and logging. \p flags must be 0. Any other value returns
 * ::GAM_ERROR_INVALID_VALUE, including when the library is not initialized.
 *
 * The call is idempotent: if the library is uninitialized or already deinitialized, the function returns
 * ::GAM_SUCCESS. After a successful deinit, entry points that require initialization return
 * ::GAM_ERROR_DEINITIALIZED. A subsequent ::gamInit(0) is allowed and starts a new initialized session.
 *
 * ::gamModelGetVersion does not require initialization and remains usable after teardown.
 *
 * @param flags Must be 0.
 *
 * @return
 * ::GAM_SUCCESS,
 * ::GAM_ERROR_INVALID_VALUE
 */
GAMresult GAMAPI gamDeinit(int flags);

/**
 * @defgroup GAM_GPU Physical GPU enumeration
 *
 * After a successful ::gamInit, the library registers one default software GPU. ::gamGpuGetCount and ::gamGpuGet
 * enumerate physical GPUs. A ::GAMgpu handle identifies one physical GPU, corresponding to a single PCIe function, and
 * must be treated as opaque.
 *
 * @{
 */

/**
 * Maximum number of physical GPUs this process may register. This is an OpenGAM policy cap, not a PCIe protocol limit.
 */
#define GAM_MAX_GPUS 16

/**
 * @brief Opaque integer handle for one physical GPU.
 *
 * A physical GPU corresponds to a single PCIe function. Obtain a handle from ::gamGpuGet after a successful
 * ::gamInit. Do not assume the value equals an ordinal or any other visible index.
 */
typedef int GAMgpu;

/**
 * @brief Returns the number of registered physical GPUs.
 *
 * Writes the number of physical GPUs into \p *count. A prior successful ::gamInit is required. A null \p count is
 * rejected; on failure \p *count is not written.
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
 * returned by ::gamGpuGetCount. A prior successful ::gamInit is required. A null \p gpu, or an out-of-range
 * \p ordinal, returns ::GAM_ERROR_INVALID_VALUE. On failure \p *gpu is not written.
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

/** @} */

#if defined(__GNUC__) && defined(GAM_BUILD_LIBRARY)
#pragma GCC visibility pop
#endif

#ifdef __cplusplus
}
#endif

#endif /* __opengam_h__ */
