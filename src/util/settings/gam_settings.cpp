/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_settings.h"

#include "gam_log.h"
#include "gam_settings_parse.h"

#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits.h>

#include <errno.h>

namespace gam
{
namespace util
{
namespace settings
{

// =====================================================================================================================
const char* skipSpaces(const char* pBegin)
{
    const char* p = pBegin;
    while (*p != '\0' && std::isspace(static_cast<unsigned char>(*p)) != 0)
    {
        ++p;
    }

    return p;
}

// =====================================================================================================================
const char* trimEnd(const char* pBegin, const char* pEnd)
{
    const char* p = pEnd;
    while (p > pBegin && std::isspace(static_cast<unsigned char>(p[-1])) != 0)
    {
        --p;
    }

    return p;
}

// =====================================================================================================================
bool copyRange(char* pDest, std::size_t destSize, const char* pBegin, const char* pEnd)
{
    const std::size_t length = static_cast<std::size_t>(pEnd - pBegin);
    if (pDest == nullptr || destSize == 0 || length + 1 > destSize)
    {
        return false;
    }

    if (length > 0)
    {
        std::memcpy(pDest, pBegin, length);
    }

    pDest[length] = '\0';

    return true;
}

// =====================================================================================================================
bool copyCString(char* pDest, std::size_t destSize, const char* pSource)
{
    if (pSource == nullptr)
    {
        return false;
    }

    return copyRange(pDest, destSize, pSource, pSource + std::strlen(pSource));
}

// =====================================================================================================================
bool parseInt(const char* pBegin, const char* pEnd, int* pValue)
{
    if (pValue == nullptr || pBegin == nullptr || pEnd == nullptr || pEnd <= pBegin)
    {
        return false;
    }

    char buffer[32];
    if (!copyRange(buffer, sizeof(buffer), pBegin, pEnd))
    {
        return false;
    }

    char* pParseEnd  = nullptr;
    errno            = 0;
    const long value = std::strtol(buffer, &pParseEnd, 10);
    if ((errno != 0) || (pParseEnd == buffer) || (*pParseEnd != '\0'))
    {
        return false;
    }

    if ((value < static_cast<long>(INT_MIN)) || (value > static_cast<long>(INT_MAX)))
    {
        return false;
    }

    *pValue = static_cast<int>(value);
    return true;
}

// =====================================================================================================================
bool parseUint64(const char* pBegin, const char* pEnd, std::uint64_t* pValue)
{
    if (pValue == nullptr || pBegin == nullptr || pEnd == nullptr || pEnd <= pBegin)
    {
        return false;
    }

    char buffer[32];
    if (!copyRange(buffer, sizeof(buffer), pBegin, pEnd))
    {
        return false;
    }

    if (buffer[0] == '-')
    {
        return false;
    }

    char* pParseEnd                = nullptr;
    errno                          = 0;
    const unsigned long long value = std::strtoull(buffer, &pParseEnd, 10);
    if ((errno != 0) || (pParseEnd == buffer) || (*pParseEnd != '\0'))
    {
        return false;
    }

    *pValue = static_cast<std::uint64_t>(value);
    return true;
}

// =====================================================================================================================
bool isValidDeviceMemorySize(std::uint64_t size)
{
    return (size >= kMinDeviceMemorySize) && (size <= kMaxDeviceMemorySize) &&
           ((size % kDeviceMemorySizeAlignment) == 0U);
}

// =====================================================================================================================
bool isValidBarSize(std::uint64_t size)
{
    return (size >= kMinBarSize) && (size <= kMaxBarSize) && ((size % kBarSizeAlignment) == 0U) &&
           ((size & (size - 1U)) == 0U);
}

// =====================================================================================================================
bool parseBool(const char* pBegin, const char* pEnd, bool* pValue)
{
    if (pValue == nullptr)
    {
        return false;
    }

    const std::size_t length = static_cast<std::size_t>(pEnd - pBegin);
    if (length == 0)
    {
        return false;
    }

    char folded[8];
    if (length >= sizeof(folded))
    {
        return false;
    }

    for (std::size_t i = 0; i < length; ++i)
    {
        folded[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(pBegin[i])));
    }

    folded[length] = '\0';

    if (std::strcmp(folded, "1") == 0 || std::strcmp(folded, "true") == 0 || std::strcmp(folded, "yes") == 0 ||
        std::strcmp(folded, "on") == 0)
    {
        *pValue = true;
        return true;
    }

    if (std::strcmp(folded, "0") == 0 || std::strcmp(folded, "false") == 0 || std::strcmp(folded, "no") == 0 ||
        std::strcmp(folded, "off") == 0)
    {
        *pValue = false;
        return true;
    }

    return false;
}

// =====================================================================================================================
bool isValidPath(const char* pBegin, const char* pEnd)
{
    const std::size_t length = static_cast<std::size_t>(pEnd - pBegin);
    return length > 0 && length < PATH_MAX;
}

namespace
{

// =====================================================================================================================
bool stripQuotes(const char** pBegin, const char** pEnd)
{
    const char* pLeft  = *pBegin;
    const char* pRight = *pEnd;
    if (pRight <= pLeft + 1)
    {
        return true;
    }

    if (*pLeft != '"' && *pLeft != '\'')
    {
        return true;
    }

    if (pRight[-1] != *pLeft)
    {
        return false;
    }

    *pBegin = pLeft + 1;
    *pEnd   = pRight - 1;
    return true;
}

// =====================================================================================================================
bool joinConfigPath(char* pDest, std::size_t destSize, const char* pDir)
{
    if (pDir == nullptr || pDir[0] == '\0')
    {
        return false;
    }

    const std::size_t dirLen  = std::strlen(pDir);
    const std::size_t nameLen = std::strlen(kSettingsFileName);
    const bool        slash   = (pDir[dirLen - 1] == '/');
    const std::size_t need    = dirLen + (slash ? 0 : 1) + nameLen;
    if (need + 1 > destSize)
    {
        return false;
    }

    std::memcpy(pDest, pDir, dirLen);
    std::size_t offset = dirLen;
    if (!slash)
    {
        pDest[offset++] = '/';
    }

    std::memcpy(pDest + offset, kSettingsFileName, nameLen);
    pDest[offset + nameLen] = '\0';
    return true;
}

// =====================================================================================================================
void applyKeyValue(Settings*   pSettings,
                   const char* pKeyBegin,
                   const char* pKeyEnd,
                   const char* pValueBegin,
                   const char* pValueEnd,
                   Source      source)
{
    char key[64];
    if (!copyRange(key, sizeof(key), pKeyBegin, pKeyEnd))
    {
        log(LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring a setting with an invalid key");
        return;
    }

    const char* pBegin = pValueBegin;
    const char* pEnd   = pValueEnd;
    if (!stripQuotes(&pBegin, &pEnd))
    {
        log(LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring invalid value for setting '%s'", key);
        return;
    }

    if (!applyNamedSetting(pSettings, key, pBegin, pEnd, source))
    {
        log(LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring unknown setting '%s'", key);
    }
}

// =====================================================================================================================
void applyLine(Settings* pSettings, const char* pLine, Source source)
{
    const char* pBegin = skipSpaces(pLine);
    if (*pBegin == '\0' || *pBegin == '#' || (pBegin[0] == '/' && pBegin[1] == '/'))
    {
        return;
    }

    const char* pEnd = trimEnd(pBegin, pBegin + std::strlen(pBegin));
    const char* pSep = pBegin;
    while (pSep < pEnd && *pSep != '=' && *pSep != ',')
    {
        ++pSep;
    }

    if (pSep == pEnd)
    {
        log(LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring invalid value");
        return;
    }

    const char* pKeyEnd     = trimEnd(pBegin, pSep);
    const char* pValueBegin = skipSpaces(pSep + 1);
    const char* pValueEnd   = trimEnd(pValueBegin, pEnd);
    if (pBegin == pKeyEnd)
    {
        log(LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring a setting with an empty key");
        return;
    }

    applyKeyValue(pSettings, pBegin, pKeyEnd, pValueBegin, pValueEnd, source);
}

// =====================================================================================================================
void applyConfigFile(Settings* pSettings, const char* pPath)
{
    if (pPath == nullptr || pPath[0] == '\0')
    {
        return;
    }

    FILE* pFile = std::fopen(pPath, "r");
    if (pFile == nullptr)
    {
        if (errno != ENOENT)
        {
            log(LogLevel::Warn, __FILE__, __LINE__, __func__, "could not open settings file '%s'", pPath);
        }
        return;
    }

    char line[4096];
    while (std::fgets(line, sizeof(line), pFile) != nullptr)
    {
        std::size_t length = std::strlen(line);
        if (length > 0 && line[length - 1] == '\n')
        {
            line[--length] = '\0';
        }

        if (length > 0 && line[length - 1] == '\r')
        {
            line[length - 1] = '\0';
        }

        applyLine(pSettings, line, Source::File);
    }

    std::fclose(pFile);
}

// =====================================================================================================================
void discoverConfigPath(char* pPath, std::size_t size)
{
    pPath[0] = '\0';

    const char* pFile = std::getenv(kEnvSettingsFile);
    if (pFile != nullptr)
    {
        const char* pBegin = skipSpaces(pFile);
        const char* pEnd   = trimEnd(pBegin, pBegin + std::strlen(pBegin));
        if (isValidPath(pBegin, pEnd) && copyRange(pPath, size, pBegin, pEnd))
        {
            return;
        }

        log(LogLevel::Warn,
            __FILE__,
            __LINE__,
            __func__,
            "ignoring invalid %s; falling back to the config directory",
            kEnvSettingsFile);
    }

    const char* pDir    = kDefaultConfigDir;
    const char* pDirEnv = std::getenv(kEnvConfigDir);
    char        dirBuf[PATH_MAX];
    dirBuf[0] = '\0';
    if (pDirEnv != nullptr)
    {
        const char* pBegin = skipSpaces(pDirEnv);
        const char* pEnd   = trimEnd(pBegin, pBegin + std::strlen(pBegin));
        if (isValidPath(pBegin, pEnd) && copyRange(dirBuf, sizeof(dirBuf), pBegin, pEnd))
        {
            pDir = dirBuf;
        }
        else
        {
            log(LogLevel::Warn,
                __FILE__,
                __LINE__,
                __func__,
                "ignoring invalid %s; falling back to '%s'",
                kEnvConfigDir,
                kDefaultConfigDir);
        }
    }

    if (!joinConfigPath(pPath, size, pDir))
    {
        joinConfigPath(pPath, size, kDefaultConfigDir);
    }
}

} // namespace

// =====================================================================================================================
const char* sourceName(Source source)
{
    switch (source)
    {
    case Source::Default:
        return "default";
    case Source::File:
        return "file";
    case Source::Environment:
        return "environment";
    }

    return "unknown";
}

// =====================================================================================================================
void load(Settings* pSettings)
{
    if (pSettings == nullptr)
    {
        return;
    }

    initializeDefaults(pSettings);

    char path[PATH_MAX];
    discoverConfigPath(path, sizeof(path));
    applyConfigFile(pSettings, path);
    applyEnvironment(pSettings);
}

} // namespace settings
} // namespace util
} // namespace gam
