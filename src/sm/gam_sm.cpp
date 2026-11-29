/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_sm.h"

namespace gam
{
namespace sm
{

// =====================================================================================================================
Sm::Sm(int index)
    : m_index(index)
{
}

// =====================================================================================================================
int Sm::index() const
{
    return m_index;
}

// =====================================================================================================================
void Sm::reset()
{
    // TODO: Reset SM execution state when the SM model owns that state.
}

} // namespace sm
} // namespace gam
