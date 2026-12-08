/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_settings.h
 * @brief Internal process settings for OpenGAM.
 *
 * Settings are loaded when `gamInit` runs. Each key starts at its catalog default, is then updated by
 * `gamModelSettings.cfg` if that file is present, and is finally updated by the matching `OPENGAM_*` environment
 * variable. A missing configuration file is not an error. Unknown keys and invalid values are reported and skipped.
 */

#ifndef OPENGAM_UTIL_SETTINGS_GAM_SETTINGS_H
#define OPENGAM_UTIL_SETTINGS_GAM_SETTINGS_H

#include <cstddef>
#include <cstdint>
#include <limits.h>

namespace gam
{
namespace util
{
namespace settings
{

/** Default directory used to discover `gamModelSettings.cfg` when `OPENGAM_CONFIG_DIR` is unset. */
inline constexpr const char kDefaultConfigDir[] = "/etc/opengam";

/** Configuration file name joined with the config directory when `OPENGAM_SETTINGS_FILE` is unset. */
inline constexpr const char kSettingsFileName[] = "gamModelSettings.cfg";

/** Catalog default number of GPCs per GPU. */
inline constexpr int kDefaultGpcCount = 1;

/** Catalog default number of TPCs per GPC. */
inline constexpr int kDefaultTpcCountPerGpc = 1;

/** Catalog default number of SMs per TPC. */
inline constexpr int kDefaultSmCountPerTpc = 1;

/** Internal software cap on GPCs per GPU. Not a public ABI constant and not `GAM_MAX_GPUS`. */
inline constexpr int kMaxGpcCount = 32;

/** Internal software cap on TPCs per GPC. Not a public ABI constant. */
inline constexpr int kMaxTpcCountPerGpc = 16;

/** Internal software cap on SMs per TPC. Not a public ABI constant. */
inline constexpr int kMaxSmCountPerTpc = 16;

/** Catalog default device-memory size in bytes (1 GiB). */
inline constexpr std::uint64_t kDefaultDeviceMemorySize = 1024ULL * 1024 * 1024;

/** Minimum allowed device-memory size in bytes (256 MiB). */
inline constexpr std::uint64_t kMinDeviceMemorySize = 256ULL * 1024 * 1024;

/** Maximum allowed device-memory size in bytes (141 GiB). */
inline constexpr std::uint64_t kMaxDeviceMemorySize = 141ULL * 1024 * 1024 * 1024;

/** Required alignment of DeviceMemorySize, in bytes. Matches the 4 KiB page size. */
inline constexpr std::uint64_t kDeviceMemorySizeAlignment = 4096;

/** Catalog default BAR1 size in bytes (256 MiB). Power of two. */
inline constexpr std::uint64_t kDefaultBar1Size = 256ULL * 1024 * 1024;

/** Catalog default BAR2 size in bytes (32 MiB). Power of two. */
inline constexpr std::uint64_t kDefaultBar2Size = 32ULL * 1024 * 1024;

/** Minimum allowed BAR size in bytes (4 KiB). */
inline constexpr std::uint64_t kMinBarSize = 4096ULL;

/** Maximum allowed BAR size in bytes (64 GiB). */
inline constexpr std::uint64_t kMaxBarSize = 64ULL * 1024 * 1024 * 1024;

/** Required alignment of Bar1Size and Bar2Size, in bytes. Matches the 4 KiB page size. */
inline constexpr std::uint64_t kBarSizeAlignment = 4096;

/**
 * Origin of an effective setting value, from lowest to highest precedence.
 */
enum class Source
{
    Default,
    File,
    Environment
};

/**
 * Effective process settings and the source of each value.
 *
 * Path fields are always NUL-terminated. An empty `settingsFile` means no explicit file was selected. An empty
 * `logFile` means the default log destination (both stderr and stdout).
 */
struct Settings
{
    // Config directory used to discover the settings file.
    char configDir[PATH_MAX];

    // Origin of configDir.
    Source configDirSource;

    // Explicit settings file path, or empty if none was selected.
    char settingsFile[PATH_MAX];

    // Origin of settingsFile.
    Source settingsFileSource;

    // When true, the effective settings are written to the logger at init.
    bool dumpSettings;

    // Origin of dumpSettings.
    Source dumpSettingsSource;

    // Log destination: stderr, stdout, a path, or empty for both stderr and stdout.
    char logFile[PATH_MAX];

    // Origin of logFile.
    Source logFileSource;

    // Number of GPCs created under each GPU.
    int gpcCount;

    // Origin of gpcCount.
    Source gpcCountSource;

    // Number of TPCs created under each GPC.
    int tpcCountPerGpc;

    // Origin of tpcCountPerGpc.
    Source tpcCountPerGpcSource;

    // Number of SMs created under each TPC.
    int smCountPerTpc;

    // Origin of smCountPerTpc.
    Source smCountPerTpcSource;

    // Device-memory size in bytes for each created GPU.
    std::uint64_t deviceMemorySize;

    // Origin of deviceMemorySize.
    Source deviceMemorySizeSource;

    // BAR1 size in bytes for each created GPU.
    std::uint64_t bar1Size;

    // Origin of bar1Size.
    Source bar1SizeSource;

    // BAR2 size in bytes for each created GPU.
    std::uint64_t bar2Size;

    // Origin of bar2Size.
    Source bar2SizeSource;
};

/**
 * Fill @p pSettings with catalog defaults, then apply the discovered configuration file, then apply `OPENGAM_*`
 * environment variables. @p pSettings must not be null.
 */
void load(Settings* pSettings);

/**
 * Write the effective values and their sources to the logger.
 */
void dumpEffective(const Settings& settings);

/**
 * Source of the string returned by ::gam::util::settings::sourceName, for tests and dump output.
 */
const char* sourceName(Source source);

} // namespace settings
} // namespace util
} // namespace gam

#endif /* OPENGAM_UTIL_SETTINGS_GAM_SETTINGS_H */
