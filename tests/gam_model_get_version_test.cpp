/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include <gtest/gtest.h>

TEST(GamModelGetVersionTest, NullPointerReturnsInvalidValue)
{
    EXPECT_EQ(gamModelGetVersion(nullptr), GAM_ERROR_INVALID_VALUE);
}

TEST(GamModelGetVersionTest, ValidPointerWritesPackedVersion)
{
    int version = -1;
    ASSERT_EQ(gamModelGetVersion(&version), GAM_SUCCESS);
    EXPECT_EQ(version, 30);
    EXPECT_EQ(version, GAM_MODEL_VERSION);
}

TEST(GamResultTest, NumericValuesMatchCudaDriverApi)
{
    EXPECT_EQ(GAM_SUCCESS, 0);
    EXPECT_EQ(GAM_ERROR_INVALID_VALUE, 1);
    EXPECT_EQ(GAM_ERROR_OUT_OF_MEMORY, 2);
    EXPECT_EQ(GAM_ERROR_NOT_INITIALIZED, 3);
    EXPECT_EQ(GAM_ERROR_DEINITIALIZED, 4);
    EXPECT_EQ(GAM_ERROR_MAP_FAILED, 205);
    EXPECT_EQ(GAM_ERROR_UNMAP_FAILED, 206);
    EXPECT_EQ(GAM_ERROR_ALREADY_MAPPED, 208);
    EXPECT_EQ(GAM_ERROR_NOT_MAPPED, 211);
    EXPECT_EQ(GAM_ERROR_INVALID_HANDLE, 400);
    EXPECT_EQ(GAM_ERROR_ILLEGAL_STATE, 401);
    EXPECT_EQ(GAM_ERROR_ILLEGAL_ADDRESS, 700);
    EXPECT_EQ(GAM_ERROR_MISALIGNED_ADDRESS, 716);
    EXPECT_EQ(GAM_ERROR_LAUNCH_FAILED, 719);
    EXPECT_EQ(GAM_ERROR_NOT_PERMITTED, 800);
    EXPECT_EQ(GAM_ERROR_UNKNOWN, 999);
}
