/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_tpc.h"

#include "gam_log.h"
#include "gam_settings.h"

#include <new>

namespace gam
{
namespace tpc
{

// =====================================================================================================================
Tpc::Tpc(int index)
    : m_index(index)
    , m_smCount(0)
    , m_pSms(nullptr)
{
}

// =====================================================================================================================
Tpc::~Tpc()
{
    destroySms();
}

// =====================================================================================================================
GAMresult Tpc::create(Tpc** ppTpc, int index, int smCountPerTpc)
{
    GAMresult result = GAM_SUCCESS;

    if (ppTpc == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create tpc, result=%d", result);
        return result;
    }

    if ((index < 0) || (smCountPerTpc < 1) || (smCountPerTpc > util::settings::kMaxSmCountPerTpc))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create tpc, result=%d", result);
        return result;
    }

    Tpc* pTpc = new (std::nothrow) Tpc(index);
    if (pTpc == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create tpc, result=%d", result);
        return result;
    }

    result = pTpc->createSms(smCountPerTpc);
    if (result != GAM_SUCCESS)
    {
        delete pTpc;
        GAM_LOG_ERROR("failed to create tpc, result=%d", result);
        return result;
    }

    *ppTpc = pTpc;
    return result;
}

// =====================================================================================================================
GAMresult Tpc::createSms(int smCountPerTpc)
{
    GAMresult result = GAM_SUCCESS;

    sm::Sm** pSms = new (std::nothrow) sm::Sm*[smCountPerTpc];
    if (pSms == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create sms, result=%d", result);
        return result;
    }

    for (int i = 0; i < smCountPerTpc; ++i)
    {
        pSms[i] = nullptr;
    }

    m_pSms    = pSms;
    m_smCount = 0;

    for (int i = 0; i < smCountPerTpc; ++i)
    {
        sm::Sm* pSm = new (std::nothrow) sm::Sm(i);
        if (pSm == nullptr)
        {
            destroySms();
            result = GAM_ERROR_OUT_OF_MEMORY;
            GAM_LOG_ERROR("failed to create sms, result=%d", result);
            return result;
        }

        m_pSms[i] = pSm;
        ++m_smCount;
    }

    return result;
}

// =====================================================================================================================
void Tpc::destroySms()
{
    if (m_pSms == nullptr)
    {
        return;
    }

    for (int i = 0; i < m_smCount; ++i)
    {
        delete m_pSms[i];
    }

    delete[] m_pSms;
    m_pSms    = nullptr;
    m_smCount = 0;
}

// =====================================================================================================================
int Tpc::index() const
{
    return m_index;
}

// =====================================================================================================================
int Tpc::smCount() const
{
    return m_smCount;
}

// =====================================================================================================================
const sm::Sm* Tpc::getSm(int index) const
{
    if ((index < 0) || (index >= m_smCount) || (m_pSms == nullptr))
    {
        return nullptr;
    }

    return m_pSms[index];
}

// =====================================================================================================================
sm::Sm* Tpc::getSm(int index)
{
    return const_cast<sm::Sm*>(static_cast<const Tpc*>(this)->getSm(index));
}

// =====================================================================================================================
void Tpc::reset()
{
    // TODO: Reset per-TPC work state when the TPC model owns that state.
    for (int i = 0; i < m_smCount; ++i)
    {
        m_pSms[i]->reset();
    }
}

} // namespace tpc
} // namespace gam
