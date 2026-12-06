/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_userd.h
 * @brief OpenGAM per-channel user doorbell state (USERD) format.
 *
 * USERD is a 512-byte, 512-byte aligned block in device memory that software uses to submit GPFIFO work. The runlist
 * channel entry names its physical address. Software writes GPFIFO_PUT; the model writes GPFIFO_GET back when a channel
 * is serviced. Other USERD words are reserved and ignored. This header is internal and is not installed.
 *
 *     0x088  GAM_USERD_GPFIFO_GET  next GPFIFO entry index the model will process (model write-back)
 *     0x08C  GAM_USERD_GPFIFO_PUT  next GPFIFO entry index software will fill (software write)
 */

#ifndef OPENGAM_CP_GAM_USERD_H
#define OPENGAM_CP_GAM_USERD_H

#include <cstdint>

/** Size in bytes of one channel's USERD block. */
#define GAM_USERD_SIZE 0x00000200U

/** Byte offset of the GPFIFO get index in USERD. */
#define GAM_USERD_GPFIFO_GET 0x00000088U

/** Byte offset of the GPFIFO put index in USERD. */
#define GAM_USERD_GPFIFO_PUT 0x0000008CU

namespace gam
{
namespace cp
{

/** Size in bytes of one channel's USERD block. */
inline constexpr std::uint64_t kUserdSize = GAM_USERD_SIZE;

/** Alignment in bytes required of a USERD physical address. */
inline constexpr std::uint64_t kUserdAlign = GAM_USERD_SIZE;

/** Return true if physAddr is aligned to kUserdAlign. */
inline bool isUserdAligned(std::uint64_t physAddr)
{
    return (physAddr & (kUserdAlign - 1U)) == 0U;
}

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_USERD_H */
