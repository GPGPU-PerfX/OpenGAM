/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_channel.h
 * @brief Internal command-processor channel that inherits a context's ASID.
 *
 * A `gam::cp::Channel` is created under a `gam::cp::Context` and inherits that context's ASID.
 * Multiple channels may share one context. The channel does not expose a public handle.
 */

#ifndef OPENGAM_CP_GAM_CHANNEL_H
#define OPENGAM_CP_GAM_CHANNEL_H

#include "gam_context.h"

#include <opengam.h>

namespace gam
{
namespace cp
{

class CmdProcessor;

class Channel
{
public:
    // Destroy this channel.
    ~Channel();

    // Not copyable.
    Channel(const Channel&) = delete;

    // Not assignable.
    Channel& operator=(const Channel&) = delete;

    // Return the ASID inherited from the context that owns this channel.
    int getAsid() const;

    // Return the context that owns this channel.
    const Context* getContext() const;

    // Return the mutable context that owns this channel.
    Context* getContext();

private:
    friend class CmdProcessor;

    // Create a channel under pContext and write the object to *ppChannel.
    static GAMresult create(Channel** ppChannel, Context* pContext);

    // Construct a channel owned by pContext.
    explicit Channel(Context* pContext);

    // Context that owns this channel.
    Context* m_pContext;
};

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_CHANNEL_H */
