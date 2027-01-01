/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_settings_parse.h
 * @brief Internal parse helpers shared by the settings loader and generated catalog code.
 */

#ifndef OPENGAM_UTIL_SETTINGS_GAM_SETTINGS_PARSE_H
#define OPENGAM_UTIL_SETTINGS_GAM_SETTINGS_PARSE_H

#include <cstddef>
#include <cstdint>

namespace gam
{
namespace util
{
namespace settings
{

// Skip leading ASCII whitespace.
const char* skipSpaces(const char* pBegin);

// Trim trailing ASCII whitespace from [pBegin, pEnd).
const char* trimEnd(const char* pBegin, const char* pEnd);

// Copy [pBegin, pEnd) into pDest and NUL-terminate it.
bool copyRange(char* pDest, std::size_t destSize, const char* pBegin, const char* pEnd);

// Copy a C string into pDest.
bool copyCString(char* pDest, std::size_t destSize, const char* pSource);

// Parse a decimal int from [pBegin, pEnd).
bool parseInt(const char* pBegin, const char* pEnd, int* pValue);

// Parse a decimal uint64 from [pBegin, pEnd).
bool parseUint64(const char* pBegin, const char* pEnd, std::uint64_t* pValue);

// Parse a boolean token from [pBegin, pEnd).
bool parseBool(const char* pBegin, const char* pEnd, bool* pValue);

// Return true when DeviceMemorySize is in range and 4 KiB aligned.
bool isValidDeviceMemorySize(std::uint64_t size);

// Return true when a BAR size is a 4 KiB aligned power of two in range.
bool isValidBarSize(std::uint64_t size);

// Return true when [pBegin, pEnd) is a non-empty path that fits in PATH_MAX.
bool isValidPath(const char* pBegin, const char* pEnd);

} // namespace settings
} // namespace util
} // namespace gam

#endif /* OPENGAM_UTIL_SETTINGS_GAM_SETTINGS_PARSE_H */
