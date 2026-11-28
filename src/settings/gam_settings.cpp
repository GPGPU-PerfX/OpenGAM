/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_settings.h"

#include "gam_log.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <errno.h>

namespace gam
{
namespace settings
{
namespace
{

constexpr const char kEnvConfigDir[]    = "OPENGAM_CONFIG_DIR";
constexpr const char kEnvSettingsFile[] = "OPENGAM_SETTINGS_FILE";
constexpr const char kEnvDumpSettings[] = "OPENGAM_DUMP_SETTINGS";
constexpr const char kEnvLogFile[]      = "OPENGAM_LOG_FILE";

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
bool isValidPath(const char* pBegin, const char* pEnd)
{
    const std::size_t length = static_cast<std::size_t>(pEnd - pBegin);
    return length > 0 && length < PATH_MAX;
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
void initializeDefaults(Settings* pSettings)
{
    copyCString(pSettings->configDir, sizeof(pSettings->configDir), kDefaultConfigDir);
    pSettings->configDirSource = Source::Default;

    pSettings->settingsFile[0]    = '\0';
    pSettings->settingsFileSource = Source::Default;

    pSettings->dumpSettings       = false;
    pSettings->dumpSettingsSource = Source::Default;

    pSettings->logFile[0]    = '\0';
    pSettings->logFileSource = Source::Default;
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
        gam::util::log(
            gam::util::LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring a setting with an invalid key");
        return;
    }

    const char* pBegin = pValueBegin;
    const char* pEnd   = pValueEnd;
    if (!stripQuotes(&pBegin, &pEnd))
    {
        gam::util::log(
            gam::util::LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring invalid value for setting '%s'", key);
        return;
    }

    if (std::strcmp(key, "ConfigDir") == 0)
    {
        if (!isValidPath(pBegin, pEnd) || !copyRange(pSettings->configDir, sizeof(pSettings->configDir), pBegin, pEnd))
        {
            gam::util::log(gam::util::LogLevel::Warn,
                           __FILE__,
                           __LINE__,
                           __func__,
                           "ignoring invalid value for setting 'ConfigDir'");
            return;
        }
        pSettings->configDirSource = source;
        return;
    }

    if (std::strcmp(key, "SettingsFile") == 0)
    {
        if (!isValidPath(pBegin, pEnd) ||
            !copyRange(pSettings->settingsFile, sizeof(pSettings->settingsFile), pBegin, pEnd))
        {
            gam::util::log(gam::util::LogLevel::Warn,
                           __FILE__,
                           __LINE__,
                           __func__,
                           "ignoring invalid value for setting 'SettingsFile'");
            return;
        }
        pSettings->settingsFileSource = source;
        return;
    }

    if (std::strcmp(key, "DumpSettings") == 0)
    {
        bool value = false;
        if (!parseBool(pBegin, pEnd, &value))
        {
            gam::util::log(gam::util::LogLevel::Warn,
                           __FILE__,
                           __LINE__,
                           __func__,
                           "ignoring invalid value for setting 'DumpSettings'");
            return;
        }
        pSettings->dumpSettings       = value;
        pSettings->dumpSettingsSource = source;
        return;
    }

    if (std::strcmp(key, "LogFile") == 0)
    {
        if (pBegin == pEnd)
        {
            pSettings->logFile[0]    = '\0';
            pSettings->logFileSource = source;
            return;
        }
        if (!isValidPath(pBegin, pEnd) || !copyRange(pSettings->logFile, sizeof(pSettings->logFile), pBegin, pEnd))
        {
            gam::util::log(gam::util::LogLevel::Warn,
                           __FILE__,
                           __LINE__,
                           __func__,
                           "ignoring invalid value for setting 'LogFile'");
            return;
        }
        pSettings->logFileSource = source;
        return;
    }

    gam::util::log(gam::util::LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring unknown setting '%s'", key);
}

// =====================================================================================================================
void applyLine(Settings* pSettings, const char* pLine, Source source)
{
    const char* pBegin = skipSpaces(pLine);
    if (*pBegin == '\0' || *pBegin == '#' || *pBegin == ';')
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
        gam::util::log(
            gam::util::LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring a setting line without a separator");
        return;
    }

    const char* pKeyEnd     = trimEnd(pBegin, pSep);
    const char* pValueBegin = skipSpaces(pSep + 1);
    const char* pValueEnd   = trimEnd(pValueBegin, pEnd);
    if (pBegin == pKeyEnd)
    {
        gam::util::log(gam::util::LogLevel::Warn, __FILE__, __LINE__, __func__, "ignoring a setting with an empty key");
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
            gam::util::log(
                gam::util::LogLevel::Warn, __FILE__, __LINE__, __func__, "could not open settings file '%s'", pPath);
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
void applyEnvString(Settings*   pSettings,
                    const char* pEnvName,
                    const char* pKey,
                    char*       pDest,
                    std::size_t destSize,
                    Source*     pSource)
{
    const char* pRaw = std::getenv(pEnvName);
    if (pRaw == nullptr)
    {
        return;
    }

    const char* pBegin = skipSpaces(pRaw);
    const char* pEnd   = trimEnd(pBegin, pBegin + std::strlen(pBegin));

    // LogFile may be explicitly empty; other paths must be non-empty and must fit the buffer.
    if (std::strcmp(pKey, "LogFile") == 0 && pBegin == pEnd)
    {
        pDest[0] = '\0';
        *pSource = Source::Environment;
        return;
    }

    if (!isValidPath(pBegin, pEnd) || !copyRange(pDest, destSize, pBegin, pEnd))
    {
        gam::util::log(gam::util::LogLevel::Warn,
                       __FILE__,
                       __LINE__,
                       __func__,
                       "ignoring invalid %s value; keeping the previous setting",
                       pEnvName);
        return;
    }

    *pSource = Source::Environment;
    (void)pKey;
}

// =====================================================================================================================
void applyEnvironment(Settings* pSettings)
{
    applyEnvString(pSettings,
                   kEnvConfigDir,
                   "ConfigDir",
                   pSettings->configDir,
                   sizeof(pSettings->configDir),
                   &pSettings->configDirSource);
    applyEnvString(pSettings,
                   kEnvSettingsFile,
                   "SettingsFile",
                   pSettings->settingsFile,
                   sizeof(pSettings->settingsFile),
                   &pSettings->settingsFileSource);

    const char* pDump = std::getenv(kEnvDumpSettings);
    if (pDump != nullptr)
    {
        const char* pBegin = skipSpaces(pDump);
        const char* pEnd   = trimEnd(pBegin, pBegin + std::strlen(pBegin));
        bool        value  = false;
        if (parseBool(pBegin, pEnd, &value))
        {
            pSettings->dumpSettings       = value;
            pSettings->dumpSettingsSource = Source::Environment;
        }
        else
        {
            gam::util::log(gam::util::LogLevel::Warn,
                           __FILE__,
                           __LINE__,
                           __func__,
                           "ignoring invalid %s value; keeping the previous setting",
                           kEnvDumpSettings);
        }
    }

    applyEnvString(
        pSettings, kEnvLogFile, "LogFile", pSettings->logFile, sizeof(pSettings->logFile), &pSettings->logFileSource);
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

        gam::util::log(gam::util::LogLevel::Warn,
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
            gam::util::log(gam::util::LogLevel::Warn,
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

// =====================================================================================================================
void dumpEffective(const Settings& settings)
{
    gam::util::log(gam::util::LogLevel::Info,
                   __FILE__,
                   __LINE__,
                   __func__,
                   "ConfigDir=%s (%s)",
                   settings.configDir,
                   sourceName(settings.configDirSource));
    gam::util::log(gam::util::LogLevel::Info,
                   __FILE__,
                   __LINE__,
                   __func__,
                   "SettingsFile=%s (%s)",
                   settings.settingsFile,
                   sourceName(settings.settingsFileSource));
    gam::util::log(gam::util::LogLevel::Info,
                   __FILE__,
                   __LINE__,
                   __func__,
                   "DumpSettings=%s (%s)",
                   settings.dumpSettings ? "true" : "false",
                   sourceName(settings.dumpSettingsSource));
    gam::util::log(gam::util::LogLevel::Info,
                   __FILE__,
                   __LINE__,
                   __func__,
                   "LogFile=%s (%s)",
                   settings.logFile,
                   sourceName(settings.logFileSource));
}

} // namespace settings
} // namespace gam
