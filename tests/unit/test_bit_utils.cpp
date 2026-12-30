/*
 *  Copyright (c) 2025, The OpenThread Authors.
 *  All rights reserved.
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions are met:
 *  1. Redistributions of source code must retain the above copyright
 *     notice, this list of conditions and the following disclaimer.
 *  2. Redistributions in binary form must reproduce the above copyright
 *     notice, this list of conditions and the following disclaimer in the
 *     documentation and/or other materials provided with the distribution.
 *  3. Neither the name of the copyright holder nor the
 *     names of its contributors may be used to endorse or promote products
 *     derived from this software without specific prior written permission.
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 *  AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 *  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 *  ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 *  LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 *  CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 *  SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 *  INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 *  CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 *  ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *  POSSIBILITY OF SUCH DAMAGE.
 */

#include <openthread/config.h>

#include "test_platform.h"
#include "test_util.hpp"

#include "common/bit_utils.hpp"

namespace ot {

void TestCountBitsInMask(void)
{
    VerifyOrQuit(CountBitsInMask(0) == 0);
    VerifyOrQuit(CountBitsInMask(1) == 1);
    VerifyOrQuit(CountBitsInMask(2) == 1);
    VerifyOrQuit(CountBitsInMask(3) == 2);
    VerifyOrQuit(CountBitsInMask(4) == 1);
    VerifyOrQuit(CountBitsInMask(7) == 3);
    VerifyOrQuit(CountBitsInMask(11) == 3);
    VerifyOrQuit(CountBitsInMask(15) == 4);
    VerifyOrQuit(CountBitsInMask(0x11) == 2);
    VerifyOrQuit(CountBitsInMask(0xef) == 7);
    VerifyOrQuit(CountBitsInMask(0xff) == 8);

    VerifyOrQuit(CountBitsInMask(0xff00) == 8);
    VerifyOrQuit(CountBitsInMask(0xaa55) == 8);
    VerifyOrQuit(CountBitsInMask(0xffff) == 16);

    VerifyOrQuit(CountBitsInMask(0x10000) == 1);
    VerifyOrQuit(CountBitsInMask(0xff0055) == 12);
    VerifyOrQuit(CountBitsInMask(0xaa0055) == 8);
    VerifyOrQuit(CountBitsInMask(0xaa007700) == 10);
    VerifyOrQuit(CountBitsInMask(0xffff0000) == 16);
    VerifyOrQuit(CountBitsInMask(0xffffffff) == 32);

    printf("TestCountBitsInMask() passed\n");
}

void TestCountMatchingBitsAllCombinations(void)
{
    // This test iterates through all possible byte combinations and
    // bit-lengths (0-8). It calculates the expected matched length
    // by exhaustively checking bits one-by-one and then verifies
    // that `CountMatchingBits()` returns the correct length.

    uint8_t firstByte = 0;

    do
    {
        uint8_t secondByte = 0;

        do
        {
            for (uint8_t blen = 0; blen <= 8; blen++)
            {
                uint16_t matchedLen = 0;

                for (uint8_t i = 0; i < blen; i++)
                {
                    uint8_t bit = (0x80 >> i);

                    if ((firstByte & bit) != (secondByte & bit))
                    {
                        break;
                    }

                    matchedLen++;
                }

                VerifyOrQuit(CountMatchingBits(&firstByte, &secondByte, blen) == matchedLen);
            }

            secondByte++;
        } while (secondByte != 0);

        firstByte++;

    } while (firstByte != 0);

    printf("TestCountMatchingBitsAllCombinations() passed\n");
}

void TestCountMatchingBitsExamples(void)
{
    struct TestCase
    {
        uint8_t mFirst[3];
        uint8_t mSecond[3];
        uint8_t mBitLength;
        uint8_t mExpectedMatchedLength;
    };

    static const TestCase kTestCases[] = {
        {{0x00, 0x00, 0x00}, {0x00, 0x11, 0x22}, 0, 0},   {{0x6d, 0x13, 0xb0}, {0x6d, 0x13, 0xb0}, 20, 20},
        {{0x6d, 0x13, 0xb0}, {0x6d, 0x13, 0xbf}, 20, 20}, {{0x6d, 0x13, 0xb0}, {0x6d, 0x13, 0xa0}, 20, 19},
        {{0x6d, 0xa3, 0xb0}, {0x6d, 0xa3, 0xa0}, 20, 19}, {{0x77, 0xa3, 0x25}, {0x77, 0xa3, 0xa5}, 20, 16},
        {{0x77, 0xa3, 0x25}, {0x77, 0xa3, 0x65}, 20, 17}, {{0x77, 0xa3, 0x25}, {0x77, 0xa3, 0x05}, 20, 18},
        {{0x77, 0xa3, 0x25}, {0x77, 0xa3, 0x05}, 18, 18}, {{0x77, 0xa3, 0x25}, {0x77, 0xa3, 0x05}, 17, 17},
    };

    for (const TestCase &testCase : kTestCases)
    {
        uint16_t matchedLen = CountMatchingBits(testCase.mFirst, testCase.mSecond, testCase.mBitLength);

        VerifyOrQuit(matchedLen == testCase.mExpectedMatchedLength);
    }

    printf("TestCountMatchingBitsExamples() passed\n");
}

void TestDetermineMinBitSize(void)
{
    VerifyOrQuit(DetermineMinBitSizeFor(0) == 1);
    VerifyOrQuit(DetermineMinBitSizeFor(1) == 1);

    VerifyOrQuit(DetermineMinBitSizeFor(2) == 2);
    VerifyOrQuit(DetermineMinBitSizeFor(3) == 2);

    VerifyOrQuit(DetermineMinBitSizeFor(4) == 3);
    VerifyOrQuit(DetermineMinBitSizeFor(6) == 3);
    VerifyOrQuit(DetermineMinBitSizeFor(7) == 3);

    VerifyOrQuit(DetermineMinBitSizeFor(8) == 4);
    VerifyOrQuit(DetermineMinBitSizeFor(11) == 4);
    VerifyOrQuit(DetermineMinBitSizeFor(15) == 4);

    VerifyOrQuit(DetermineMinBitSizeFor(16) == 5);
    VerifyOrQuit(DetermineMinBitSizeFor(30) == 5);
    VerifyOrQuit(DetermineMinBitSizeFor(32) == 6);

    VerifyOrQuit(DetermineMinBitSizeFor(127) == 7);
    VerifyOrQuit(DetermineMinBitSizeFor(128) == 8);
    VerifyOrQuit(DetermineMinBitSizeFor(255) == 8);
    VerifyOrQuit(DetermineMinBitSizeFor(256) == 9);
    VerifyOrQuit(DetermineMinBitSizeFor(500) == 9);

    VerifyOrQuit(DetermineMinBitSizeFor(1000) == 10);
    VerifyOrQuit(DetermineMinBitSizeFor(1023) == 10);
    VerifyOrQuit(DetermineMinBitSizeFor(1024) == 11);
    VerifyOrQuit(DetermineMinBitSizeFor(2000) == 11);

    VerifyOrQuit(DetermineMinBitSizeFor(0xffff) == 16);
    VerifyOrQuit(DetermineMinBitSizeFor(0x10000) == 17);

    VerifyOrQuit(DetermineMinBitSizeFor(0x7fffffff) == 31);
    VerifyOrQuit(DetermineMinBitSizeFor(0x80000000) == 32);
    VerifyOrQuit(DetermineMinBitSizeFor(0xffffffff) == 32);

    printf("TestDetermineMinBitSize() passed\n");
}

void TestMaskForBitSize(void)
{
    VerifyOrQuit(MaskForBitSize<uint8_t>(0) == 0);
    VerifyOrQuit(MaskForBitSize<uint8_t>(1) == 0x01);
    VerifyOrQuit(MaskForBitSize<uint8_t>(2) == 0x03);
    VerifyOrQuit(MaskForBitSize<uint8_t>(3) == 0x07);
    VerifyOrQuit(MaskForBitSize<uint8_t>(4) == 0x0f);
    VerifyOrQuit(MaskForBitSize<uint8_t>(7) == 0x7f);
    VerifyOrQuit(MaskForBitSize<uint8_t>(8) == 0xff);
    VerifyOrQuit(MaskForBitSize<uint8_t>(9) == 0xff);

    VerifyOrQuit(MaskForBitSize<uint16_t>(0) == 0);
    VerifyOrQuit(MaskForBitSize<uint16_t>(7) == 0x007f);
    VerifyOrQuit(MaskForBitSize<uint16_t>(8) == 0x00ff);
    VerifyOrQuit(MaskForBitSize<uint16_t>(11) == 0x07ff);
    VerifyOrQuit(MaskForBitSize<uint16_t>(16) == 0xffff);
    VerifyOrQuit(MaskForBitSize<uint16_t>(20) == 0xffff);

    VerifyOrQuit(MaskForBitSize<uint32_t>(0) == 0);
    VerifyOrQuit(MaskForBitSize<uint32_t>(16) == 0x0000ffff);
    VerifyOrQuit(MaskForBitSize<uint32_t>(31) == 0x7fffffff);
    VerifyOrQuit(MaskForBitSize<uint32_t>(32) == 0xffffffff);
    VerifyOrQuit(MaskForBitSize<uint32_t>(33) == 0xffffffff);

    VerifyOrQuit(MaskForBitSize<uint64_t>(0) == 0);
    VerifyOrQuit(MaskForBitSize<uint64_t>(32) == 0xffffffffULL);
    VerifyOrQuit(MaskForBitSize<uint64_t>(63) == 0x7fffffffffffffffULL);
    VerifyOrQuit(MaskForBitSize<uint64_t>(64) == 0xffffffffffffffffULL);
    VerifyOrQuit(MaskForBitSize<uint64_t>(65) == 0xffffffffffffffffULL);

    // Compile-time checks

    static_assert(MaskForBitSize<uint8_t>(0) == 0, "MaskForBitSize<uint8_t>(0) failed");
    static_assert(MaskForBitSize<uint8_t>(1) == 0x01, "MaskForBitSize<uint8_t>(1) failed");
    static_assert(MaskForBitSize<uint8_t>(2) == 0x03, "MaskForBitSize<uint8_t>(2) failed");
    static_assert(MaskForBitSize<uint8_t>(3) == 0x07, "MaskForBitSize<uint8_t>(3) failed");
    static_assert(MaskForBitSize<uint8_t>(4) == 0x0f, "MaskForBitSize<uint8_t>(4) failed");
    static_assert(MaskForBitSize<uint8_t>(7) == 0x7f, "MaskForBitSize<uint8_t>(7) failed");
    static_assert(MaskForBitSize<uint8_t>(8) == 0xff, "MaskForBitSize<uint8_t>(8) failed");
    static_assert(MaskForBitSize<uint8_t>(9) == 0xff, "MaskForBitSize<uint8_t>(9) failed");

    static_assert(MaskForBitSize<uint16_t>(0) == 0, "MaskForBitSize<uint16_t>(0) failed");
    static_assert(MaskForBitSize<uint16_t>(7) == 0x007f, "MaskForBitSize<uint16_t>(7) failed");
    static_assert(MaskForBitSize<uint16_t>(8) == 0x00ff, "MaskForBitSize<uint16_t>(8) failed");
    static_assert(MaskForBitSize<uint16_t>(11) == 0x07ff, "MaskForBitSize<uint16_t>(11) failed");
    static_assert(MaskForBitSize<uint16_t>(16) == 0xffff, "MaskForBitSize<uint16_t>(16) failed");
    static_assert(MaskForBitSize<uint16_t>(20) == 0xffff, "MaskForBitSize<uint16_t>(20) failed");

    static_assert(MaskForBitSize<uint32_t>(0) == 0, "MaskForBitSize<uint32_t>(0) failed");
    static_assert(MaskForBitSize<uint32_t>(16) == 0x0000ffff, "MaskForBitSize<uint32_t>(16) failed");
    static_assert(MaskForBitSize<uint32_t>(31) == 0x7fffffff, "MaskForBitSize<uint32_t>(31) failed");
    static_assert(MaskForBitSize<uint32_t>(32) == 0xffffffff, "MaskForBitSize<uint32_t>(32) failed");
    static_assert(MaskForBitSize<uint32_t>(33) == 0xffffffff, "MaskForBitSize<uint32_t>(33) failed");

    static_assert(MaskForBitSize<uint64_t>(0) == 0, "MaskForBitSize<uint64_t>(0) failed");
    static_assert(MaskForBitSize<uint64_t>(32) == 0xffffffffULL, "MaskForBitSize<uint64_t>(32) failed");
    static_assert(MaskForBitSize<uint64_t>(63) == 0x7fffffffffffffffULL, "MaskForBitSize<uint64_t>(63) failed");
    static_assert(MaskForBitSize<uint64_t>(64) == 0xffffffffffffffffULL, "MaskForBitSize<uint64_t>(64) failed");
    static_assert(MaskForBitSize<uint64_t>(65) == 0xffffffffffffffffULL, "MaskForBitSize<uint64_t>(65) failed");

    printf("TestMaskForBitSize() passed\n");
}

template <typename UintType> void VerifyBitOffsetOfMaskForAllBits(void)
{
    for (uint8_t bit = 0; bit < static_cast<uint8_t>(BitSizeOf(UintType)); bit++)
    {
        UintType singleBitMask = static_cast<UintType>(static_cast<UintType>(1) << bit);
        UintType upperBitsMask = static_cast<UintType>(NumericLimits<UintType>::kMax << bit);

        VerifyOrQuit(BitOffsetOfMask(singleBitMask) == bit);
        VerifyOrQuit(BitOffsetOfMask(upperBitsMask) == bit);
    }
}

void TestBitOffsetOfMask(void)
{
    static_assert(BitOffsetOfMask<uint8_t>(0x01) == 0, "BitOffsetOfMask<uint8_t>(0x01) failed");
    static_assert(BitOffsetOfMask<uint8_t>(0x02) == 1, "BitOffsetOfMask<uint8_t>(0x02) failed");
    static_assert(BitOffsetOfMask<uint8_t>(0x0c) == 2, "BitOffsetOfMask<uint8_t>(0x0c) failed");
    static_assert(BitOffsetOfMask<uint8_t>(0xf0) == 4, "BitOffsetOfMask<uint8_t>(0xf0) failed");
    static_assert(BitOffsetOfMask<uint8_t>(0x80) == 7, "BitOffsetOfMask<uint8_t>(0x80) failed");
    static_assert(BitOffsetOfMask<uint8_t>(0xff) == 0, "BitOffsetOfMask<uint8_t>(0xff) failed");

    static_assert(BitOffsetOfMask<uint16_t>(0x0001) == 0, "BitOffsetOfMask<uint16_t>(0x0001) failed");
    static_assert(BitOffsetOfMask<uint16_t>(0x0080) == 7, "BitOffsetOfMask<uint16_t>(0x0080) failed");
    static_assert(BitOffsetOfMask<uint16_t>(0x0100) == 8, "BitOffsetOfMask<uint16_t>(0x0100) failed");
    static_assert(BitOffsetOfMask<uint16_t>(0xfc00) == 10, "BitOffsetOfMask<uint16_t>(0xfc00) failed");
    static_assert(BitOffsetOfMask<uint16_t>(0x8000) == 15, "BitOffsetOfMask<uint16_t>(0x8000) failed");
    static_assert(BitOffsetOfMask<uint16_t>(0xffff) == 0, "BitOffsetOfMask<uint16_t>(0xffff) failed");

    static_assert(BitOffsetOfMask<uint32_t>(0x00000001U) == 0, "BitOffsetOfMask<uint32_t>(0x00000001U) failed");
    static_assert(BitOffsetOfMask<uint32_t>(0x00010000U) == 16, "BitOffsetOfMask<uint32_t>(0x00010000U) failed");
    static_assert(BitOffsetOfMask<uint32_t>(0x00f00000U) == 20, "BitOffsetOfMask<uint32_t>(0x00f00000U) failed");
    static_assert(BitOffsetOfMask<uint32_t>(0x80000000U) == 31, "BitOffsetOfMask<uint32_t>(0x80000000U) failed");
    static_assert(BitOffsetOfMask<uint32_t>(0xffffffffU) == 0, "BitOffsetOfMask<uint32_t>(0xffffffffU) failed");

    static_assert(BitOffsetOfMask<uint64_t>(0x0000000000000001ULL) == 0, "BitOffsetOfMask<uint64_t>(lsb) failed");
    static_assert(BitOffsetOfMask<uint64_t>(0x0000000100000000ULL) == 32, "BitOffsetOfMask<uint64_t>(bit 32) failed");
    static_assert(BitOffsetOfMask<uint64_t>(0x00ff000000000000ULL) == 48, "BitOffsetOfMask<uint64_t>(bit 48) failed");
    static_assert(BitOffsetOfMask<uint64_t>(0x8000000000000000ULL) == 63, "BitOffsetOfMask<uint64_t>(msb) failed");
    static_assert(BitOffsetOfMask<uint64_t>(0xffffffffffffffffULL) == 0, "BitOffsetOfMask<uint64_t>(all) failed");

    VerifyBitOffsetOfMaskForAllBits<uint8_t>();
    VerifyBitOffsetOfMaskForAllBits<uint16_t>();
    VerifyBitOffsetOfMaskForAllBits<uint32_t>();
    VerifyBitOffsetOfMaskForAllBits<uint64_t>();

    printf("TestBitOffsetOfMask() passed\n");
}

static bool GetMaskBit(const uint8_t *aMask, uint16_t aBitIndex)
{
    return (aMask[aBitIndex / kBitsPerByte] & (0x80 >> (aBitIndex % kBitsPerByte))) != 0;
}

void TestClearTrailingBits(void)
{
    static const uint8_t kPatterns[][8] = {
        {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff},
        {0xb3, 0x81, 0x0d, 0x2b, 0x75, 0x17, 0x93, 0x1f},
    };

    uint8_t mask[sizeof(kPatterns[0])];

    // Bit length 0 must be a no-op (safe even with `nullptr`).
    ClearTrailingBits(nullptr, 0);

    for (uint16_t bitLen = 0; bitLen <= static_cast<uint16_t>(BitSizeOf(kPatterns[0])); bitLen++)
    {
        uint16_t numBytes  = BytesForBitSize(bitLen);
        uint16_t totalBits = numBytes * kBitsPerByte;

        for (const auto &pattern : kPatterns)
        {
            memcpy(mask, pattern, sizeof(mask));
            ClearTrailingBits(mask, bitLen);

            for (uint16_t bitIndex = 0; bitIndex < bitLen; bitIndex++)
            {
                VerifyOrQuit(GetMaskBit(mask, bitIndex) == GetMaskBit(pattern, bitIndex));
            }

            for (uint16_t bitIndex = bitLen; bitIndex < totalBits; bitIndex++)
            {
                VerifyOrQuit(!GetMaskBit(mask, bitIndex));
            }

            VerifyOrQuit(memcmp(mask + numBytes, pattern + numBytes, sizeof(mask) - numBytes) == 0);
        }
    }

    printf("TestClearTrailingBits() passed\n");
}

void TestRotateBitmask(void)
{
    // We use a 64-bit De Bruijn sequence B(2, 6) where every 6-bit
    // window (000000 through 111111) appears exactly once, every prefix
    // of length >= 2 is aperiodic, and every byte has its LSB set to 1.

    static const uint8_t kPattern[8] = {0xb3, 0x81, 0x0d, 0x2b, 0x75, 0x17, 0x93, 0x1f};

    uint8_t mask[sizeof(kPattern)];

    for (uint16_t bitLen = 0; bitLen <= static_cast<uint16_t>(BitSizeOf(kPattern)); bitLen++)
    {
        uint16_t numBytes  = BytesForBitSize(bitLen);
        uint16_t totalBits = numBytes * kBitsPerByte;

        for (uint16_t shift = 0; shift <= static_cast<uint16_t>(BitSizeOf(kPattern) * 2 + 5); shift++)
        {
            memcpy(mask, kPattern, sizeof(mask));

            if ((bitLen % kBitsPerByte) != 0)
            {
                mask[numBytes - 1] |= MaskForBitSize<uint8_t>(kBitsPerByte - (bitLen % kBitsPerByte));
            }

            RotateBitmask(mask, bitLen, shift);

            for (uint16_t srcIndex = 0; srcIndex < bitLen; srcIndex++)
            {
                uint16_t dstIndex = (srcIndex + shift) % bitLen;

                VerifyOrQuit(GetMaskBit(mask, dstIndex) == GetMaskBit(kPattern, srcIndex));
            }

            // Verify that unused trailing bits in the last byte are cleared
            // and any remaining bytes beyond `numBytes` are unchanged.

            for (uint16_t bitIndex = bitLen; bitIndex < totalBits; bitIndex++)
            {
                VerifyOrQuit(!GetMaskBit(mask, bitIndex));
            }

            VerifyOrQuit(memcmp(mask + numBytes, kPattern + numBytes, sizeof(mask) - numBytes) == 0);
        }
    }

    printf("TestRotateBitmask() passed\n");
}

} // namespace ot

int main(void)
{
    ot::TestCountBitsInMask();
    ot::TestCountMatchingBitsAllCombinations();
    ot::TestCountMatchingBitsExamples();
    ot::TestDetermineMinBitSize();
    ot::TestMaskForBitSize();
    ot::TestBitOffsetOfMask();
    ot::TestClearTrailingBits();
    ot::TestRotateBitmask();

    printf("All tests passed\n");
    return 0;
}
