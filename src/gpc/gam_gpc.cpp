/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_gpc.h"

#include "gam_log.h"
#include "gam_settings.h"

#include <new>

namespace gam
{
namespace gpc
{

// =====================================================================================================================
Gpc::Gpc(int index)
    : m_index(index)
    , m_tpcCount(0)
    , m_pTpcs(nullptr)
{
}

// =====================================================================================================================
Gpc::~Gpc()
{
    destroyTpcs();
}

// =====================================================================================================================
GAMresult Gpc::create(Gpc** ppGpc, int index, int tpcCountPerGpc, int smCountPerTpc)
{
    GAMresult result = GAM_SUCCESS;

    if (ppGpc == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpc, result=%d", result);
        return result;
    }

    if ((index < 0) || (tpcCountPerGpc < 1) || (tpcCountPerGpc > util::settings::kMaxTpcCountPerGpc) ||
        (smCountPerTpc < 1) || (smCountPerTpc > util::settings::kMaxSmCountPerTpc))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpc, result=%d", result);
        return result;
    }

    Gpc* pGpc = new (std::nothrow) Gpc(index);
    if (pGpc == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create gpc, result=%d", result);
        return result;
    }

    result = pGpc->createTpcs(tpcCountPerGpc, smCountPerTpc);
    if (result != GAM_SUCCESS)
    {
        delete pGpc;
        GAM_LOG_ERROR("failed to create gpc, result=%d", result);
        return result;
    }

    *ppGpc = pGpc;
    return result;
}

// =====================================================================================================================
GAMresult Gpc::createTpcs(int tpcCountPerGpc, int smCountPerTpc)
{
    GAMresult result = GAM_SUCCESS;

    tpc::Tpc** pTpcs = new (std::nothrow) tpc::Tpc*[tpcCountPerGpc];
    if (pTpcs == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create tpcs, result=%d", result);
        return result;
    }

    for (int i = 0; i < tpcCountPerGpc; ++i)
    {
        pTpcs[i] = nullptr;
    }

    m_pTpcs    = pTpcs;
    m_tpcCount = 0;

    for (int i = 0; i < tpcCountPerGpc; ++i)
    {
        tpc::Tpc* pTpc = nullptr;
        result         = tpc::Tpc::create(&pTpc, i, smCountPerTpc);
        if (result != GAM_SUCCESS)
        {
            destroyTpcs();
            GAM_LOG_ERROR("failed to create tpcs, result=%d", result);
            return result;
        }

        m_pTpcs[i] = pTpc;
        ++m_tpcCount;
    }

    return result;
}

// =====================================================================================================================
void Gpc::destroyTpcs()
{
    if (m_pTpcs == nullptr)
    {
        return;
    }

    for (int i = 0; i < m_tpcCount; ++i)
    {
        delete m_pTpcs[i];
    }

    delete[] m_pTpcs;
    m_pTpcs    = nullptr;
    m_tpcCount = 0;
}

// =====================================================================================================================
int Gpc::index() const
{
    return m_index;
}

// =====================================================================================================================
int Gpc::tpcCount() const
{
    return m_tpcCount;
}

// =====================================================================================================================
const tpc::Tpc* Gpc::getTpc(int index) const
{
    if ((index < 0) || (index >= m_tpcCount) || (m_pTpcs == nullptr))
    {
        return nullptr;
    }

    return m_pTpcs[index];
}

// =====================================================================================================================
tpc::Tpc* Gpc::getTpc(int index)
{
    return const_cast<tpc::Tpc*>(static_cast<const Gpc*>(this)->getTpc(index));
}

// =====================================================================================================================
void Gpc::reset()
{
    // TODO: Reset per-GPC work state when the GPC model owns that state.
    for (int i = 0; i < m_tpcCount; ++i)
    {
        m_pTpcs[i]->reset();
    }
}

} // namespace gpc
} // namespace gam
