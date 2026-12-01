/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_field.h
 * @brief Bit-field helpers for 32-bit register values.
 *
 * A register field is written as a `high:low` pair, such as `#define GAM_REG_MC_BOOT_0_ARCHITECTURE 31:24`. The
 * expression `(1 ? field)` yields the high bit and `(0 ? field)` yields the low bit. The macros below expand a field
 * into those two bit positions and call the constexpr helpers in `gam::util`. Every helper requires
 * `low <= high <= 31`; other values yield an undefined result.
 */

#ifndef OPENGAM_UTIL_GAM_FIELD_H
#define OPENGAM_UTIL_GAM_FIELD_H

#include <cstdint>

namespace gam
{
namespace util
{

/**
 * Returns the mask of bits @p low through @p high inclusive in a 32-bit value.
 */
constexpr std::uint32_t getFieldMask(unsigned high, unsigned low) noexcept
{
    return (0xFFFFFFFFU >> (31U - high)) & (0xFFFFFFFFU << low);
}

/**
 * Returns the value of bits @p low through @p high of @p reg, shifted down to bit 0.
 */
constexpr std::uint32_t getField(unsigned high, unsigned low, std::uint32_t reg) noexcept
{
    return (reg & getFieldMask(high, low)) >> low;
}

/**
 * Returns @p reg with bits @p low through @p high replaced by @p value. Bits of @p value that do not fit in the field
 * are discarded.
 */
constexpr std::uint32_t setField(unsigned high, unsigned low, std::uint32_t reg, std::uint32_t value) noexcept
{
    return (reg & ~getFieldMask(high, low)) | ((value << low) & getFieldMask(high, low));
}

} // namespace util
} // namespace gam

/** High bit of a `high:low` field. */
#define GAM_FIELD_HIGH(field) (1 ? field)

/** Low bit of a `high:low` field. */
#define GAM_FIELD_LOW(field) (0 ? field)

/** Mask of a `high:low` field in a 32-bit register value. */
#define GAM_FIELD_MASK(field) (::gam::util::getFieldMask(GAM_FIELD_HIGH(field), GAM_FIELD_LOW(field)))

/** Value of a `high:low` field in @p reg, shifted down to bit 0. */
#define GAM_FIELD_GET(field, reg) (::gam::util::getField(GAM_FIELD_HIGH(field), GAM_FIELD_LOW(field), (reg)))

/** @p reg with the `high:low` field replaced by @p value. */
#define GAM_FIELD_SET(field, reg, value)                                                                               \
    (::gam::util::setField(GAM_FIELD_HIGH(field), GAM_FIELD_LOW(field), (reg), (value)))

#endif /* OPENGAM_UTIL_GAM_FIELD_H */
