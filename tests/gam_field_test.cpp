/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_field.h"

#include <cstdint>
#include <gtest/gtest.h>

#define GAM_TEST_FIELD_LOW_BYTE  7 : 0
#define GAM_TEST_FIELD_MIDDLE    19 : 12
#define GAM_TEST_FIELD_TOP_BIT   31 : 31
#define GAM_TEST_FIELD_FULL_WORD 31 : 0

TEST(GamUtilFieldTest, HighAndLowExpandFromTheFieldPair)
{
    EXPECT_EQ(GAM_FIELD_HIGH(GAM_TEST_FIELD_MIDDLE), 19);
    EXPECT_EQ(GAM_FIELD_LOW(GAM_TEST_FIELD_MIDDLE), 12);
    EXPECT_EQ(GAM_FIELD_HIGH(GAM_TEST_FIELD_TOP_BIT), 31);
    EXPECT_EQ(GAM_FIELD_LOW(GAM_TEST_FIELD_TOP_BIT), 31);
}

TEST(GamUtilFieldTest, MaskCoversExactlyTheFieldBits)
{
    EXPECT_EQ(GAM_FIELD_MASK(GAM_TEST_FIELD_LOW_BYTE), 0x000000FFU);
    EXPECT_EQ(GAM_FIELD_MASK(GAM_TEST_FIELD_MIDDLE), 0x000FF000U);
    EXPECT_EQ(GAM_FIELD_MASK(GAM_TEST_FIELD_TOP_BIT), 0x80000000U);
    EXPECT_EQ(GAM_FIELD_MASK(GAM_TEST_FIELD_FULL_WORD), 0xFFFFFFFFU);
}

TEST(GamUtilFieldTest, GetShiftsTheFieldDownToBitZero)
{
    const std::uint32_t reg = 0x8AB45C21U;
    EXPECT_EQ(GAM_FIELD_GET(GAM_TEST_FIELD_LOW_BYTE, reg), 0x21U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_TEST_FIELD_MIDDLE, reg), 0x45U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_TEST_FIELD_TOP_BIT, reg), 1U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_TEST_FIELD_FULL_WORD, reg), reg);
}

TEST(GamUtilFieldTest, SetReplacesOnlyTheFieldAndDiscardsExcessBits)
{
    const std::uint32_t reg = 0xFFFFFFFFU;
    EXPECT_EQ(GAM_FIELD_SET(GAM_TEST_FIELD_MIDDLE, reg, 0x12U), 0xFFF12FFFU);
    EXPECT_EQ(GAM_FIELD_SET(GAM_TEST_FIELD_MIDDLE, 0U, 0x1ABU), 0x000AB000U);
    EXPECT_EQ(GAM_FIELD_SET(GAM_TEST_FIELD_TOP_BIT, 0U, 1U), 0x80000000U);
    EXPECT_EQ(GAM_FIELD_SET(GAM_TEST_FIELD_FULL_WORD, 0U, 0x12345678U), 0x12345678U);
}

TEST(GamUtilFieldTest, HelpersAreConstantExpressions)
{
    static_assert(GAM_FIELD_MASK(GAM_TEST_FIELD_MIDDLE) == 0x000FF000U, "mask must be a constant expression");
    static_assert(GAM_FIELD_GET(GAM_TEST_FIELD_MIDDLE, 0x00045000U) == 0x45U, "get must be a constant expression");
    static_assert(GAM_FIELD_SET(GAM_TEST_FIELD_LOW_BYTE, 0U, 0x7U) == 0x7U, "set must be a constant expression");
}
