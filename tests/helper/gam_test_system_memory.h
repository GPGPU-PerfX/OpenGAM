/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_test_system_memory.h
 * @brief Test-only system-memory bus backed by registered host buffers.
 *
 * `tests::helper::GamTestSystemMemory` maps bus addresses to host buffers for the public system-memory interface. It
 * records each request and can inject failures. Linked only into `gamUnittests`.
 */

#ifndef OPENGAM_TESTS_HELPER_GAM_TEST_SYSTEM_MEMORY_H
#define OPENGAM_TESTS_HELPER_GAM_TEST_SYSTEM_MEMORY_H

#include <opengam.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace tests
{
namespace helper
{

struct GamTestSystemMemoryRequest
{
    // Bus address of the request.
    std::uint64_t busAddr;

    // Byte length of the request.
    std::size_t size;

    // Access flags passed to the callback.
    std::uint32_t accessFlags;

    // True for a write request.
    bool isWrite;
};

class GamTestSystemMemory
{
public:
    // Construct an empty mapping with no injected failure.
    GamTestSystemMemory();

    // Register host buffer pBytes[0 .. size) at busAddr. Regions must not overlap.
    void map(std::uint64_t busAddr, void* pBytes, std::size_t size);

    // Clear recorded requests.
    void clearRequests();

    // Return the recorded requests in order.
    const std::vector<GamTestSystemMemoryRequest>& getRequests() const;

    // Force the next callback to return failResult, or disable injection with GAM_SUCCESS.
    void setInjectedResult(GAMresult failResult);

    // Build the public interface that routes through this object.
    GAMsystemMemoryInterface makeInterface();

    // Public callback entry points used by makeInterface.
    static GAMresult GAMAPI
    readCallback(void* userData, uint64_t busAddr, void* dst, size_t size, uint32_t accessFlags);
    static GAMresult GAMAPI
    writeCallback(void* userData, uint64_t busAddr, const void* src, size_t size, uint32_t accessFlags);

private:
    struct Region
    {
        std::uint64_t busAddr;
        std::uint8_t* pBytes;
        std::size_t   size;
    };

    // Copy size bytes at busAddr into pDst or from pSrc, recording the request.
    GAMresult access(std::uint64_t busAddr, void* pHost, std::size_t size, std::uint32_t accessFlags, bool isWrite);

    // Find the region that fully covers [busAddr, busAddr + size).
    const Region* findRegion(std::uint64_t busAddr, std::size_t size) const;

    // Registered host regions.
    std::vector<Region> m_regions;

    // Recorded requests.
    std::vector<GamTestSystemMemoryRequest> m_requests;

    // Injected failure for the next callback, or GAM_SUCCESS when disabled.
    GAMresult m_injectedResult;
};

} // namespace helper
} // namespace tests

#endif /* OPENGAM_TESTS_HELPER_GAM_TEST_SYSTEM_MEMORY_H */
