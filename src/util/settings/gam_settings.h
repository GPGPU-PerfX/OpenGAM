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
    char   configDir[PATH_MAX];
    Source configDirSource;

    char   settingsFile[PATH_MAX];
    Source settingsFileSource;

    bool   dumpSettings;
    Source dumpSettingsSource;

    char   logFile[PATH_MAX];
    Source logFileSource;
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
