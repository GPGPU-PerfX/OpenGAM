/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_settings.h"

#include "gam_log.h"

#include <cstdlib>
#include <fstream>
#include <string>
#include <limits.h>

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

struct WarningCapture
{
    int         warningCount = 0;
    std::string messages;
};

void captureWarnings(gam::util::LogLevel level, const char* pMessage, void* pUser)
{
    auto* pCapture = static_cast<WarningCapture*>(pUser);
    if (level == gam::util::LogLevel::Warn)
    {
        ++pCapture->warningCount;
        if (pMessage != nullptr)
        {
            pCapture->messages += pMessage;
            pCapture->messages += '\n';
        }
    }
}

} // namespace

class GamUtilSettingsLoadTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        unsetOpenGamEnv();
        m_dir = testing::TempDir();
        m_cfg = m_dir + "opengam-settings-parse.cfg";
        std::remove(m_cfg.c_str());
    }

    void TearDown() override
    {
        gam::util::unregisterLogCallback();
        unsetOpenGamEnv();
        std::remove(m_cfg.c_str());
    }

    std::string m_dir;
    std::string m_cfg;
};

TEST_F(GamUtilSettingsLoadTest, ParsesCommentsCommaEqualsAndQuotes)
{
    const std::string cfg = m_dir + "gamModelSettings.cfg";
    writeFile(cfg,
              "# this is a comment\n"
              "// another comment\n"
              "\n"
              "  \n"
              "LogFile,\"/tmp/quoted log.log\"\n"
              "DumpSettings = true\n"
              "SettingsFile='/tmp/quoted settings.cfg'\n");
    // Discover the file through the config directory so OPENGAM_SETTINGS_FILE does not
    // overwrite the quoted SettingsFile value from the file.
    ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);

    gam::util::settings::Settings settings{};
    gam::util::settings::load(&settings);

    EXPECT_STREQ(settings.logFile, "/tmp/quoted log.log");
    EXPECT_EQ(settings.logFileSource, gam::util::settings::Source::File);
    EXPECT_TRUE(settings.dumpSettings);
    EXPECT_EQ(settings.dumpSettingsSource, gam::util::settings::Source::File);
    EXPECT_STREQ(settings.settingsFile, "/tmp/quoted settings.cfg");
    EXPECT_EQ(settings.settingsFileSource, gam::util::settings::Source::File);
}

TEST_F(GamUtilSettingsLoadTest, SemicolonCommentIsInvalidValue)
{
    writeFile(m_cfg,
              "; not a comment\n"
              "DumpSettings=true\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);

    WarningCapture capture;
    gam::util::registerLogCallback(captureWarnings, &capture);

    gam::util::settings::Settings settings{};
    gam::util::settings::load(&settings);

    EXPECT_TRUE(settings.dumpSettings);
    EXPECT_EQ(settings.dumpSettingsSource, gam::util::settings::Source::File);
    EXPECT_GE(capture.warningCount, 1);
    EXPECT_NE(capture.messages.find("ignoring invalid value"), std::string::npos);
}

TEST_F(GamUtilSettingsLoadTest, InvalidEnvironmentKeepsFileValue)
{
    writeFile(m_cfg, "DumpSettings=true\nLogFile=stdout\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_DUMP_SETTINGS", "maybe", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_LOG_FILE", std::string(PATH_MAX, 'x').c_str(), 1), 0);

    gam::util::settings::Settings settings{};
    gam::util::settings::load(&settings);

    EXPECT_TRUE(settings.dumpSettings);
    EXPECT_EQ(settings.dumpSettingsSource, gam::util::settings::Source::File);
    EXPECT_STREQ(settings.logFile, "stdout");
    EXPECT_EQ(settings.logFileSource, gam::util::settings::Source::File);
}

TEST_F(GamUtilSettingsLoadTest, EnvOverridesConfigFile)
{
    writeFile(m_cfg, "DumpSettings=false\nLogFile=stderr\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_DUMP_SETTINGS", "true", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_LOG_FILE", "stdout", 1), 0);

    gam::util::settings::Settings settings{};
    gam::util::settings::load(&settings);

    EXPECT_TRUE(settings.dumpSettings);
    EXPECT_EQ(settings.dumpSettingsSource, gam::util::settings::Source::Environment);
    EXPECT_STREQ(settings.logFile, "stdout");
    EXPECT_EQ(settings.logFileSource, gam::util::settings::Source::Environment);
}

TEST_F(GamUtilSettingsLoadTest, SettingsFileAndConfigDirDiscovery)
{
    const std::string dirCfg = m_dir + "gamModelSettings.cfg";
    writeFile(dirCfg, "LogFile=stderr\n");
    ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);

    gam::util::settings::Settings fromDir{};
    gam::util::settings::load(&fromDir);
    EXPECT_STREQ(fromDir.logFile, "stderr");
    EXPECT_EQ(fromDir.logFileSource, gam::util::settings::Source::File);

    writeFile(m_cfg, "LogFile=stdout\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);
    gam::util::settings::Settings fromFile{};
    gam::util::settings::load(&fromFile);
    EXPECT_STREQ(fromFile.logFile, "stdout");
    EXPECT_EQ(fromFile.logFileSource, gam::util::settings::Source::File);
}

TEST_F(GamUtilSettingsLoadTest, InvalidSettingsFileEnvFallsBackToConfigDir)
{
    const std::string dirCfg = m_dir + "gamModelSettings.cfg";
    writeFile(dirCfg, "LogFile=stderr\n");
    ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", "   ", 1), 0);

    gam::util::settings::Settings settings{};
    gam::util::settings::load(&settings);
    EXPECT_STREQ(settings.logFile, "stderr");
    EXPECT_EQ(settings.logFileSource, gam::util::settings::Source::File);
    EXPECT_STREQ(settings.settingsFile, "");
}

TEST_F(GamUtilSettingsLoadTest, DefaultsDoNotRequireHostConfigDirectory)
{
    // Point both discovery keys at paths that do not exist so this test never opens /etc/perfx.
    ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", (m_dir + "no-such-opengam-dir").c_str(), 1), 0);

    gam::util::settings::Settings settings{};
    gam::util::settings::load(&settings);

    EXPECT_STREQ(settings.configDir, (m_dir + "no-such-opengam-dir").c_str());
    EXPECT_EQ(settings.configDirSource, gam::util::settings::Source::Environment);
    EXPECT_STREQ(settings.settingsFile, "");
    EXPECT_FALSE(settings.dumpSettings);
    EXPECT_STREQ(settings.logFile, "");
    EXPECT_EQ(settings.logFileSource, gam::util::settings::Source::Default);
    EXPECT_EQ(settings.gpcCount, 1);
    EXPECT_EQ(settings.gpcCountSource, gam::util::settings::Source::Default);
    EXPECT_EQ(settings.tpcCountPerGpc, 1);
    EXPECT_EQ(settings.tpcCountPerGpcSource, gam::util::settings::Source::Default);
    EXPECT_EQ(settings.smCountPerTpc, 1);
    EXPECT_EQ(settings.smCountPerTpcSource, gam::util::settings::Source::Default);
    EXPECT_EQ(settings.deviceMemorySize, gam::util::settings::kDefaultDeviceMemorySize);
    EXPECT_EQ(settings.deviceMemorySizeSource, gam::util::settings::Source::Default);
}

TEST_F(GamUtilSettingsLoadTest, TopologyCountsFromFileAndEnvironment)
{
    writeFile(m_cfg, "GpcCount=2\nTpcCountPerGpc=3\nSmCountPerTpc=4\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);

    gam::util::settings::Settings fromFile{};
    gam::util::settings::load(&fromFile);
    EXPECT_EQ(fromFile.gpcCount, 2);
    EXPECT_EQ(fromFile.gpcCountSource, gam::util::settings::Source::File);
    EXPECT_EQ(fromFile.tpcCountPerGpc, 3);
    EXPECT_EQ(fromFile.tpcCountPerGpcSource, gam::util::settings::Source::File);
    EXPECT_EQ(fromFile.smCountPerTpc, 4);
    EXPECT_EQ(fromFile.smCountPerTpcSource, gam::util::settings::Source::File);

    ASSERT_EQ(::setenv("OPENGAM_GPC_COUNT", "5", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_TPC_COUNT_PER_GPC", "6", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_SM_COUNT_PER_TPC", "7", 1), 0);

    gam::util::settings::Settings fromEnv{};
    gam::util::settings::load(&fromEnv);
    EXPECT_EQ(fromEnv.gpcCount, 5);
    EXPECT_EQ(fromEnv.gpcCountSource, gam::util::settings::Source::Environment);
    EXPECT_EQ(fromEnv.tpcCountPerGpc, 6);
    EXPECT_EQ(fromEnv.tpcCountPerGpcSource, gam::util::settings::Source::Environment);
    EXPECT_EQ(fromEnv.smCountPerTpc, 7);
    EXPECT_EQ(fromEnv.smCountPerTpcSource, gam::util::settings::Source::Environment);
}

TEST_F(GamUtilSettingsLoadTest, InvalidTopologyCountsKeepPreviousValues)
{
    writeFile(m_cfg, "GpcCount=2\nTpcCountPerGpc=3\nSmCountPerTpc=4\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_GPC_COUNT", "0", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_TPC_COUNT_PER_GPC", "17", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_SM_COUNT_PER_TPC", "-1", 1), 0);

    gam::util::settings::Settings settings{};
    gam::util::settings::load(&settings);
    EXPECT_EQ(settings.gpcCount, 2);
    EXPECT_EQ(settings.gpcCountSource, gam::util::settings::Source::File);
    EXPECT_EQ(settings.tpcCountPerGpc, 3);
    EXPECT_EQ(settings.tpcCountPerGpcSource, gam::util::settings::Source::File);
    EXPECT_EQ(settings.smCountPerTpc, 4);
    EXPECT_EQ(settings.smCountPerTpcSource, gam::util::settings::Source::File);
}

TEST_F(GamUtilSettingsLoadTest, TopologyCountsAboveCapAreSkipped)
{
    writeFile(m_cfg,
              "GpcCount=33\n"
              "TpcCountPerGpc=17\n"
              "SmCountPerTpc=17\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);

    gam::util::settings::Settings settings{};
    gam::util::settings::load(&settings);
    EXPECT_EQ(settings.gpcCount, 1);
    EXPECT_EQ(settings.gpcCountSource, gam::util::settings::Source::Default);
    EXPECT_EQ(settings.tpcCountPerGpc, 1);
    EXPECT_EQ(settings.tpcCountPerGpcSource, gam::util::settings::Source::Default);
    EXPECT_EQ(settings.smCountPerTpc, 1);
    EXPECT_EQ(settings.smCountPerTpcSource, gam::util::settings::Source::Default);

    ASSERT_EQ(::setenv("OPENGAM_GPC_COUNT", "32", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_TPC_COUNT_PER_GPC", "16", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_SM_COUNT_PER_TPC", "16", 1), 0);
    gam::util::settings::Settings atCap{};
    gam::util::settings::load(&atCap);
    EXPECT_EQ(atCap.gpcCount, 32);
    EXPECT_EQ(atCap.tpcCountPerGpc, 16);
    EXPECT_EQ(atCap.smCountPerTpc, 16);
    EXPECT_EQ(atCap.gpcCountSource, gam::util::settings::Source::Environment);
    EXPECT_EQ(atCap.tpcCountPerGpcSource, gam::util::settings::Source::Environment);
    EXPECT_EQ(atCap.smCountPerTpcSource, gam::util::settings::Source::Environment);
}

TEST_F(GamUtilSettingsLoadTest, DeviceMemorySizeFromFileAndEnvironment)
{
    writeFile(m_cfg, "DeviceMemorySize=268435456\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);

    gam::util::settings::Settings fromFile{};
    gam::util::settings::load(&fromFile);
    EXPECT_EQ(fromFile.deviceMemorySize, gam::util::settings::kMinDeviceMemorySize);
    EXPECT_EQ(fromFile.deviceMemorySizeSource, gam::util::settings::Source::File);

    ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", "1073741824", 1), 0);
    gam::util::settings::Settings fromEnv{};
    gam::util::settings::load(&fromEnv);
    EXPECT_EQ(fromEnv.deviceMemorySize, gam::util::settings::kDefaultDeviceMemorySize);
    EXPECT_EQ(fromEnv.deviceMemorySizeSource, gam::util::settings::Source::Environment);
}

TEST_F(GamUtilSettingsLoadTest, InvalidDeviceMemorySizeKeepsPreviousValue)
{
    writeFile(m_cfg, "DeviceMemorySize=268435456\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", "0", 1), 0);

    gam::util::settings::Settings settings{};
    gam::util::settings::load(&settings);
    EXPECT_EQ(settings.deviceMemorySize, gam::util::settings::kMinDeviceMemorySize);
    EXPECT_EQ(settings.deviceMemorySizeSource, gam::util::settings::Source::File);
}

TEST_F(GamUtilSettingsLoadTest, UnalignedOrOutOfRangeDeviceMemorySizeIsSkipped)
{
    writeFile(m_cfg,
              "DeviceMemorySize=268435457\n"); // 256 MiB + 1, not a 4 KiB multiple
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);

    gam::util::settings::Settings unaligned{};
    gam::util::settings::load(&unaligned);
    EXPECT_EQ(unaligned.deviceMemorySize, gam::util::settings::kDefaultDeviceMemorySize);
    EXPECT_EQ(unaligned.deviceMemorySizeSource, gam::util::settings::Source::Default);

    writeFile(m_cfg, "DeviceMemorySize=268431360\n"); // 256 MiB - 4 KiB
    gam::util::settings::Settings belowMin{};
    gam::util::settings::load(&belowMin);
    EXPECT_EQ(belowMin.deviceMemorySize, gam::util::settings::kDefaultDeviceMemorySize);
    EXPECT_EQ(belowMin.deviceMemorySizeSource, gam::util::settings::Source::Default);

    writeFile(m_cfg, "DeviceMemorySize=151397601280\n"); // 141 GiB + 4 KiB
    gam::util::settings::Settings aboveMax{};
    gam::util::settings::load(&aboveMax);
    EXPECT_EQ(aboveMax.deviceMemorySize, gam::util::settings::kDefaultDeviceMemorySize);
    EXPECT_EQ(aboveMax.deviceMemorySizeSource, gam::util::settings::Source::Default);

    writeFile(m_cfg, "DeviceMemorySize=151397597184\n"); // 141 GiB
    gam::util::settings::Settings atMax{};
    gam::util::settings::load(&atMax);
    EXPECT_EQ(atMax.deviceMemorySize, gam::util::settings::kMaxDeviceMemorySize);
    EXPECT_EQ(atMax.deviceMemorySizeSource, gam::util::settings::Source::File);

    ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", "268435456", 1), 0);
    gam::util::settings::Settings atMin{};
    gam::util::settings::load(&atMin);
    EXPECT_EQ(atMin.deviceMemorySize, gam::util::settings::kMinDeviceMemorySize);
    EXPECT_EQ(atMin.deviceMemorySizeSource, gam::util::settings::Source::Environment);
}

TEST(GamUtilSettingsModuleTest, ReportsOwningModule)
{
    EXPECT_STREQ(gam::util::settings::moduleName("GpcCount"), "GPC");
    EXPECT_STREQ(gam::util::settings::moduleName("DeviceMemorySize"), "MEMORY");
    EXPECT_STREQ(gam::util::settings::moduleName("Bar1Size"), "BAR");
    EXPECT_STREQ(gam::util::settings::moduleName("LogFile"), "UTIL");
    EXPECT_EQ(gam::util::settings::moduleName("NotAKey"), nullptr);
    EXPECT_EQ(gam::util::settings::moduleName(nullptr), nullptr);
}
