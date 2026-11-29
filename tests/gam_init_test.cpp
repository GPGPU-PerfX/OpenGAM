/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_global_manager.h"
#include "gam_log.h"

#include <cstdlib>
#include <fstream>
#include <string>

#include <gtest/gtest.h>
#include <stdio.h>

namespace
{

const char* kEnvNames[] = {
    "OPENGAM_CONFIG_DIR",
    "OPENGAM_SETTINGS_FILE",
    "OPENGAM_DUMP_SETTINGS",
    "OPENGAM_LOG_FILE",
    "OPENGAM_GPC_COUNT",
    "OPENGAM_TPC_COUNT_PER_GPC",
    "OPENGAM_SM_COUNT_PER_TPC",
    "OPENGAM_DEVICE_MEMORY_SIZE",
};

void unsetOpenGamEnv()
{
    for (const char* pName : kEnvNames)
    {
        ::unsetenv(pName);
    }
}

void writeFile(const std::string& path, const std::string& contents)
{
    std::ofstream out(path.c_str(), std::ios::trunc);
    ASSERT_TRUE(out.good());
    out << contents;
    out.close();
}

std::string readFile(const std::string& path)
{
    std::ifstream in(path.c_str());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

struct ErrorCapture
{
    int         errorCount = 0;
    std::string lastError;
};

void captureErrors(gam::util::LogLevel level, const char* pMessage, void* pUser)
{
    auto* pCapture = static_cast<ErrorCapture*>(pUser);
    if (level == gam::util::LogLevel::Error)
    {
        ++pCapture->errorCount;
        pCapture->lastError = pMessage != nullptr ? pMessage : "";
    }
}

} // namespace

class GamInitTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ::testing::FLAGS_gtest_death_test_style = "threadsafe";
        gam::core::GlobalManager::getInstance().deinit();
        unsetOpenGamEnv();
        m_dir = testing::TempDir();
        std::remove((m_dir + "gamModelSettings.cfg").c_str());
        // A private config directory keeps tests off the host /etc/opengam path.
        ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);
    }

    void TearDown() override
    {
        gam::util::unregisterLogCallback();
        gam::core::GlobalManager::getInstance().deinit();
        unsetOpenGamEnv();
        std::remove((m_dir + "gamModelSettings.cfg").c_str());
    }

    std::string m_dir;
};

TEST_F(GamInitTest, ZeroFlagsSucceeds)
{
    EXPECT_EQ(gamInit(0), GAM_SUCCESS);
}

TEST_F(GamInitTest, NonzeroFlagsReturnsInvalidValue)
{
    EXPECT_EQ(gamInit(1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamInit(-1), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamInitTest, NonzeroFlagsLogsOneErrorInDebugBuilds)
{
    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    EXPECT_EQ(gamInit(7), GAM_ERROR_INVALID_VALUE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 1);
    EXPECT_NE(capture.lastError.find("failed to initialize, result=1"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamInitTest, SuccessfulInitLogsNoError)
{
    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    EXPECT_EQ(gamInit(0), GAM_SUCCESS);
    EXPECT_EQ(gamInit(0), GAM_SUCCESS);
    EXPECT_EQ(capture.errorCount, 0);
}

TEST_F(GamInitTest, NullVersionLogsOneErrorWithoutInit)
{
    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    EXPECT_EQ(gamModelGetVersion(nullptr), GAM_ERROR_INVALID_VALUE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 1);
    EXPECT_NE(capture.lastError.find("failed to get version, result=1"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamInitTest, NonzeroFlagsRejectedWhenAlreadyInitialized)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    EXPECT_EQ(gamInit(1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamInit(0), GAM_SUCCESS);
}

TEST_F(GamInitTest, SecondInitSucceedsWithoutReload)
{
    const std::string firstLog  = m_dir + "first.log";
    const std::string secondLog = m_dir + "second.log";
    std::remove(firstLog.c_str());
    std::remove(secondLog.c_str());

    ASSERT_EQ(::setenv("OPENGAM_LOG_FILE", firstLog.c_str(), 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_DUMP_SETTINGS", "true", 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    const std::string firstContents = readFile(firstLog);
    EXPECT_NE(firstContents.find("DumpSettings=true"), std::string::npos);
    EXPECT_NE(firstContents.find("LogFile=" + firstLog), std::string::npos);

    ASSERT_EQ(::setenv("OPENGAM_LOG_FILE", secondLog.c_str(), 1), 0);
    EXPECT_EQ(gamInit(0), GAM_SUCCESS);

    std::ifstream second(secondLog.c_str());
    EXPECT_FALSE(second.good() && second.peek() != std::char_traits<char>::eof());
    const std::string firstAfter = readFile(firstLog);
    EXPECT_EQ(firstAfter, firstContents);

    std::remove(firstLog.c_str());
    std::remove(secondLog.c_str());
}

TEST_F(GamInitTest, GetVersionWorksWithoutInit)
{
    int version = -1;
    ASSERT_EQ(gamModelGetVersion(&version), GAM_SUCCESS);
    EXPECT_EQ(version, GAM_MODEL_VERSION);
}

TEST_F(GamInitTest, GetVersionWorksAfterInit)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    int version = -1;
    ASSERT_EQ(gamModelGetVersion(&version), GAM_SUCCESS);
    EXPECT_EQ(version, GAM_MODEL_VERSION);
}

TEST_F(GamInitTest, MissingConfigFileSucceeds)
{
    const std::string missing = m_dir + "missing-dir/gamModelSettings.cfg";
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", missing.c_str(), 1), 0);
    EXPECT_EQ(gamInit(0), GAM_SUCCESS);
}

TEST_F(GamInitTest, UnknownAndInvalidKeysDoNotFailInit)
{
    writeFile(m_dir + "gamModelSettings.cfg",
              "NotAKey=1\n"
              "DumpSettings=maybe\n"
              "LogFile=stderr\n");
    EXPECT_EQ(gamInit(0), GAM_SUCCESS);
}

TEST_F(GamInitTest, DumpSettingsAndLogFileAreApplied)
{
    const std::string path = m_dir + "applied.log";
    std::remove(path.c_str());
    ASSERT_EQ(::setenv("OPENGAM_LOG_FILE", path.c_str(), 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_DUMP_SETTINGS", "true", 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    const std::string contents = readFile(path);
    EXPECT_NE(contents.find("ConfigDir="), std::string::npos);
    EXPECT_NE(contents.find("SettingsFile="), std::string::npos);
    EXPECT_NE(contents.find("DumpSettings=true"), std::string::npos);
    EXPECT_NE(contents.find("(environment)"), std::string::npos);
    EXPECT_NE(contents.find("LogFile=" + path), std::string::npos);
    EXPECT_NE(contents.find("GpcCount=1 (default)"), std::string::npos);
    EXPECT_NE(contents.find("TpcCountPerGpc=1 (default)"), std::string::npos);
    EXPECT_NE(contents.find("SmCountPerTpc=1 (default)"), std::string::npos);
    std::remove(path.c_str());
}

TEST_F(GamInitTest, ProcessExitAfterInitIsClean)
{
    const std::string dir = m_dir;
    EXPECT_EXIT(
        {
            unsetOpenGamEnv();
            if (::setenv("OPENGAM_CONFIG_DIR", dir.c_str(), 1) != 0)
            {
                std::_Exit(2);
            }
            if (gamInit(0) != GAM_SUCCESS)
            {
                std::_Exit(3);
            }
            std::exit(0);
        },
        ::testing::ExitedWithCode(0),
        "");
}
