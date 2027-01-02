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

#include "gam_settings_generated.h"

namespace gam
{
namespace util
{
namespace settings
{

/**
 * Fill @p pSettings with catalog defaults, then apply the discovered configuration file, then apply `OPENGAM_*`
 * environment variables. @p pSettings must not be null.
 */
void load(Settings* pSettings);

} // namespace settings
} // namespace util
} // namespace gam

#endif /* OPENGAM_UTIL_SETTINGS_GAM_SETTINGS_H */
