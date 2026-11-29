/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_log.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace
{

struct Capture
{
    std::vector<std::pair<gam::util::LogLevel, std::string>> records;
};

void captureCallback(gam::util::LogLevel level, const char* message, void* user)
{
    auto* capture = static_cast<Capture*>(user);
    capture->records.emplace_back(level, message != nullptr ? message : "");
}

class GamUtilLogTest : public ::testing::Test
{
protected:
    void TearDown() override
    {
        gam::util::unregisterLogCallback();
        ::unsetenv("OPENGAM_LOG_FILE");
    }
};

std::string readFile(const std::string& path)
{
    std::ifstream in(path);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace

TEST_F(GamUtilLogTest, MacrosAreNoOpsInReleaseOrEmitInDebug)
{
    Capture capture;
    gam::util::registerLogCallback(captureCallback, &capture);

    const int before    = 0;
    int       evaluated = before;

    GAM_LOG_ERROR("error-record %d", ++evaluated);
    GAM_LOG_WARN("warn-record %d", ++evaluated);
    GAM_LOG_INFO("info-record %d", ++evaluated);
    GAM_LOG_TRACE("trace-record %d", ++evaluated);

#if defined(OGAM_ENABLE_DEBUG)
    ASSERT_EQ(capture.records.size(), 4u);
    EXPECT_EQ(evaluated, before + 4);

    EXPECT_EQ(capture.records[0].first, gam::util::LogLevel::Error);
    EXPECT_EQ(capture.records[1].first, gam::util::LogLevel::Warn);
    EXPECT_EQ(capture.records[2].first, gam::util::LogLevel::Info);
    EXPECT_EQ(capture.records[3].first, gam::util::LogLevel::Trace);

    const std::string& error = capture.records[0].second;
    EXPECT_NE(error.find("[ERROR]"), std::string::npos);
    EXPECT_NE(error.find("gam_log_test.cpp"), std::string::npos);
    EXPECT_NE(error.find("error-record 1"), std::string::npos);
    EXPECT_EQ(error.find('\033'), std::string::npos);

    EXPECT_NE(capture.records[1].second.find("[WARN]"), std::string::npos);
    EXPECT_NE(capture.records[1].second.find("warn-record 2"), std::string::npos);
    EXPECT_NE(capture.records[2].second.find("[INFO]"), std::string::npos);
    EXPECT_NE(capture.records[2].second.find("info-record 3"), std::string::npos);
    EXPECT_NE(capture.records[3].second.find("[TRACE]"), std::string::npos);
    EXPECT_NE(capture.records[3].second.find("trace-record 4"), std::string::npos);

    // The formatted record includes a line number and the enclosing function (TestBody under GoogleTest), so a later
    // failure can be traced to this call site.
    EXPECT_NE(error.find("gam_log_test.cpp:"), std::string::npos);
    EXPECT_NE(error.find("TestBody"), std::string::npos);
#else
    EXPECT_TRUE(capture.records.empty());
    EXPECT_EQ(evaluated, before);
#endif
}

TEST_F(GamUtilLogTest, UnregisterLogCallbackClearsCallback)
{
    Capture first;
    Capture second;

    gam::util::registerLogCallback(captureCallback, &first);
    gam::util::unregisterLogCallback();
    gam::util::registerLogCallback(captureCallback, &second);

    GAM_LOG_INFO("after-unregister");

#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_TRUE(first.records.empty());
    ASSERT_EQ(second.records.size(), 1u);
    EXPECT_NE(second.records[0].second.find("after-unregister"), std::string::npos);
#else
    EXPECT_TRUE(first.records.empty());
    EXPECT_TRUE(second.records.empty());
#endif
}

TEST_F(GamUtilLogTest, DumpLogsToMemoryCopiesAccumulatedRecords)
{
    std::size_t needed = 0;
    ASSERT_TRUE(gam::util::dumpLogsToMemory(nullptr, &needed));

    GAM_LOG_INFO("dump-memory-token");

    std::size_t after = 0;
    ASSERT_TRUE(gam::util::dumpLogsToMemory(nullptr, &after));

#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_GT(after, needed);

    std::string buffer(after + 1, '\0');
    std::size_t size = buffer.size();
    ASSERT_TRUE(gam::util::dumpLogsToMemory(buffer.data(), &size));
    EXPECT_EQ(size, after);
    EXPECT_NE(buffer.find("dump-memory-token"), std::string::npos);
    EXPECT_EQ(buffer.find('\033'), std::string::npos);
#else
    EXPECT_EQ(after, needed);

    EXPECT_FALSE(gam::util::dumpLogsToMemory(nullptr, nullptr));
#endif

    EXPECT_FALSE(gam::util::dumpLogsToMemory(nullptr, nullptr));
}

TEST_F(GamUtilLogTest, DumpLogsToFileWritesAccumulatedRecords)
{
    GAM_LOG_WARN("dump-file-token");

    const std::string path = testing::TempDir() + "opengam-dump-logs.txt";
    std::remove(path.c_str());

#if defined(OGAM_ENABLE_DEBUG)
    ASSERT_TRUE(gam::util::dumpLogsToFile(path.c_str()));
    const std::string contents = readFile(path);
    EXPECT_NE(contents.find("dump-file-token"), std::string::npos);
    EXPECT_EQ(contents.find('\033'), std::string::npos);
#else
    ASSERT_TRUE(gam::util::dumpLogsToFile(path.c_str()));
    const std::string contents = readFile(path);
    EXPECT_EQ(contents.find("dump-file-token"), std::string::npos);
#endif

    EXPECT_FALSE(gam::util::dumpLogsToFile(nullptr));
    EXPECT_FALSE(gam::util::dumpLogsToFile(""));
    std::remove(path.c_str());
}

TEST_F(GamUtilLogTest, EnvLogFileWritesToDestination)
{
    const std::string path = testing::TempDir() + "opengam-env-log.txt";
    std::remove(path.c_str());

    ASSERT_EQ(::setenv("OPENGAM_LOG_FILE", path.c_str(), 1), 0);

    GAM_LOG_ERROR("env-file-token");

#if defined(OGAM_ENABLE_DEBUG)
    const std::string contents = readFile(path);
    EXPECT_NE(contents.find("env-file-token"), std::string::npos);
    EXPECT_EQ(contents.find('\033'), std::string::npos);
#else
    std::ifstream in(path);
    EXPECT_FALSE(in.good() && in.peek() != std::char_traits<char>::eof());
#endif

    std::remove(path.c_str());
}
