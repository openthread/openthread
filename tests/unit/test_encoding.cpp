/*
 *  Copyright (c) 2026, The OpenThread Authors.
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

#include <string.h>

#include "test_platform.h"
#include "test_util.hpp"

#include "common/encoding.hpp"

namespace ot {

void TestReverse32(void)
{
    static constexpr uint32_t kTestValues[] = {
        0x00000000U, 0xffffffffU, 0x00000001U, 0x80000000U, 0x55555555U, 0xaaaaaaaaU,
        0x0f0f0f0fU, 0xf0f0f0f0U, 0x0000ffffU, 0xffff0000U, 0x12345678U, 0xdeadbeefU,
    };

    static_assert(Reverse32(0x00000000U) == 0x00000000U, "Reverse32(0) failed");
    static_assert(Reverse32(0xffffffffU) == 0xffffffffU, "Reverse32(0xffffffff) failed");
    static_assert(Reverse32(0x00000001U) == 0x80000000U, "Reverse32(lsb) failed");
    static_assert(Reverse32(0x80000000U) == 0x00000001U, "Reverse32(msb) failed");
    static_assert(Reverse32(0x55555555U) == 0xaaaaaaaaU, "Reverse32(0x55555555) failed");
    static_assert(Reverse32(0xaaaaaaaaU) == 0x55555555U, "Reverse32(0xaaaaaaaa) failed");
    static_assert(Reverse32(0x0f0f0f0fU) == 0xf0f0f0f0U, "Reverse32(0x0f0f0f0f) failed");
    static_assert(Reverse32(0x0000ffffU) == 0xffff0000U, "Reverse32(0x0000ffff) failed");
    static_assert(Reverse32(0x12345678U) == 0x1e6a2c48U, "Reverse32(0x12345678) failed");
    static_assert(Reverse32(0xdeadbeefU) == 0xf77db57bU, "Reverse32(0xdeadbeef) failed");
    static_assert(Reverse32(Reverse32(0x12345678U)) == 0x12345678U, "Reverse32 involution failed");

    for (uint8_t bit = 0; bit < 32; bit++)
    {
        uint32_t value    = static_cast<uint32_t>(1U) << bit;
        uint32_t expected = static_cast<uint32_t>(1U) << (31 - bit);

        VerifyOrQuit(Reverse32(value) == expected);
    }

    for (uint32_t value : kTestValues)
    {
        uint32_t expected = 0;

        for (uint8_t bit = 0; bit < 32; bit++)
        {
            if ((value & (static_cast<uint32_t>(1U) << bit)) != 0)
            {
                expected |= static_cast<uint32_t>(1U) << (31 - bit);
            }
        }

        VerifyOrQuit(Reverse32(value) == expected);
        VerifyOrQuit(Reverse32(Reverse32(value)) == value);
    }

    printf("TestReverse32() passed\n");
}

void TestHostSwap(void)
{
    static constexpr uint8_t  kVal8  = 0x12U;
    static constexpr uint16_t kVal16 = 0x1234U;
    static constexpr uint32_t kVal32 = 0x12345678UL;
    static constexpr uint64_t kVal64 = 0x0123456789abcdefULL;

    static constexpr uint16_t kSwapped16 = 0x3412U;
    static constexpr uint32_t kSwapped32 = 0x78563412UL;
    static constexpr uint64_t kSwapped64 = 0xefcdab8967452301ULL;

#if BYTE_ORDER_BIG_ENDIAN
    static constexpr uint16_t kExpectedBig16    = kVal16;
    static constexpr uint32_t kExpectedBig32    = kVal32;
    static constexpr uint64_t kExpectedBig64    = kVal64;
    static constexpr uint16_t kExpectedLittle16 = kSwapped16;
    static constexpr uint32_t kExpectedLittle32 = kSwapped32;
    static constexpr uint64_t kExpectedLittle64 = kSwapped64;
#else
    static constexpr uint16_t kExpectedBig16    = kSwapped16;
    static constexpr uint32_t kExpectedBig32    = kSwapped32;
    static constexpr uint64_t kExpectedBig64    = kSwapped64;
    static constexpr uint16_t kExpectedLittle16 = kVal16;
    static constexpr uint32_t kExpectedLittle32 = kVal32;
    static constexpr uint64_t kExpectedLittle64 = kVal64;
#endif

    static constexpr uint8_t  kTestValues8[]  = {0x00U, 0x01U, 0x12U, 0x80U, 0xffU};
    static constexpr uint16_t kTestValues16[] = {0x0000U, 0x0001U, 0x1234U, 0x8000U, 0xffffU};
    static constexpr uint32_t kTestValues32[] = {0x00000000UL, 0x00000001UL, 0x12345678UL, 0x80000000UL, 0xffffffffUL};
    static constexpr uint64_t kTestValues64[] = {
        0x0000000000000000ULL, 0x0000000000000001ULL, 0x0123456789abcdefULL,
        0x8000000000000000ULL, 0xffffffffffffffffULL,
    };

    static_assert(BigEndian::HostSwap<uint8_t>(kVal8) == kVal8, "BigEndian::HostSwap<uint8_t> failed");
    static_assert(BigEndian::HostSwap<uint16_t>(kVal16) == kExpectedBig16, "BigEndian::HostSwap<uint16_t> failed");
    static_assert(BigEndian::HostSwap<uint32_t>(kVal32) == kExpectedBig32, "BigEndian::HostSwap<uint32_t> failed");
    static_assert(BigEndian::HostSwap<uint64_t>(kVal64) == kExpectedBig64, "BigEndian::HostSwap<uint64_t> failed");

    static_assert(BigEndian::HostSwap(kVal8) == kVal8, "BigEndian::HostSwap(uint8_t) failed");
    static_assert(BigEndian::HostSwap(kVal16) == kExpectedBig16, "BigEndian::HostSwap(uint16_t) failed");
    static_assert(BigEndian::HostSwap(kVal32) == kExpectedBig32, "BigEndian::HostSwap(uint32_t) failed");
    static_assert(BigEndian::HostSwap(kVal64) == kExpectedBig64, "BigEndian::HostSwap(uint64_t) failed");

    static_assert(LittleEndian::HostSwap<uint8_t>(kVal8) == kVal8, "LittleEndian::HostSwap<uint8_t> failed");
    static_assert(LittleEndian::HostSwap<uint16_t>(kVal16) == kExpectedLittle16,
                  "LittleEndian::HostSwap<uint16_t> failed");
    static_assert(LittleEndian::HostSwap<uint32_t>(kVal32) == kExpectedLittle32,
                  "LittleEndian::HostSwap<uint32_t> failed");
    static_assert(LittleEndian::HostSwap<uint64_t>(kVal64) == kExpectedLittle64,
                  "LittleEndian::HostSwap<uint64_t> failed");

    static_assert(LittleEndian::HostSwap(kVal8) == kVal8, "LittleEndian::HostSwap(uint8_t) failed");
    static_assert(LittleEndian::HostSwap(kVal16) == kExpectedLittle16, "LittleEndian::HostSwap(uint16_t) failed");
    static_assert(LittleEndian::HostSwap(kVal32) == kExpectedLittle32, "LittleEndian::HostSwap(uint32_t) failed");
    static_assert(LittleEndian::HostSwap(kVal64) == kExpectedLittle64, "LittleEndian::HostSwap(uint64_t) failed");

    static_assert(HostSwap<kBigEndian>(kVal8) == kVal8, "HostSwap<kBigEndian, uint8_t> failed");
    static_assert(HostSwap<kBigEndian>(kVal16) == kExpectedBig16, "HostSwap<kBigEndian, uint16_t> failed");
    static_assert(HostSwap<kBigEndian>(kVal32) == kExpectedBig32, "HostSwap<kBigEndian, uint32_t> failed");
    static_assert(HostSwap<kBigEndian>(kVal64) == kExpectedBig64, "HostSwap<kBigEndian, uint64_t> failed");

    static_assert(HostSwap<kLittleEndian>(kVal8) == kVal8, "HostSwap<kLittleEndian, uint8_t> failed");
    static_assert(HostSwap<kLittleEndian>(kVal16) == kExpectedLittle16, "HostSwap<kLittleEndian, uint16_t> failed");
    static_assert(HostSwap<kLittleEndian>(kVal32) == kExpectedLittle32, "HostSwap<kLittleEndian, uint32_t> failed");
    static_assert(HostSwap<kLittleEndian>(kVal64) == kExpectedLittle64, "HostSwap<kLittleEndian, uint64_t> failed");

    static_assert(HostSwap<kBigEndian>(HostSwap<kBigEndian>(kVal64)) == kVal64, "BigEndian involution failed");
    static_assert(HostSwap<kLittleEndian>(HostSwap<kLittleEndian>(kVal64)) == kVal64, "LittleEndian involution failed");

    for (uint8_t value : kTestValues8)
    {
        VerifyOrQuit(BigEndian::HostSwap<uint8_t>(value) == value);
        VerifyOrQuit(BigEndian::HostSwap(value) == value);
        VerifyOrQuit(LittleEndian::HostSwap<uint8_t>(value) == value);
        VerifyOrQuit(LittleEndian::HostSwap(value) == value);
        VerifyOrQuit(HostSwap<kBigEndian>(value) == value);
        VerifyOrQuit(HostSwap<kLittleEndian>(value) == value);
    }

    for (uint16_t value : kTestValues16)
    {
        uint16_t expectedBig    = BigEndian::HostSwap16(value);
        uint16_t expectedLittle = LittleEndian::HostSwap16(value);

        VerifyOrQuit(BigEndian::HostSwap<uint16_t>(value) == expectedBig);
        VerifyOrQuit(BigEndian::HostSwap(value) == expectedBig);
        VerifyOrQuit(BigEndian::HostSwap(expectedBig) == value);
        VerifyOrQuit(LittleEndian::HostSwap<uint16_t>(value) == expectedLittle);
        VerifyOrQuit(LittleEndian::HostSwap(value) == expectedLittle);
        VerifyOrQuit(LittleEndian::HostSwap(expectedLittle) == value);
        VerifyOrQuit(HostSwap<kBigEndian>(value) == expectedBig);
        VerifyOrQuit(HostSwap<kLittleEndian>(value) == expectedLittle);
    }

    for (uint32_t value : kTestValues32)
    {
        uint32_t expectedBig    = BigEndian::HostSwap32(value);
        uint32_t expectedLittle = LittleEndian::HostSwap32(value);

        VerifyOrQuit(BigEndian::HostSwap<uint32_t>(value) == expectedBig);
        VerifyOrQuit(BigEndian::HostSwap(value) == expectedBig);
        VerifyOrQuit(BigEndian::HostSwap(expectedBig) == value);
        VerifyOrQuit(LittleEndian::HostSwap<uint32_t>(value) == expectedLittle);
        VerifyOrQuit(LittleEndian::HostSwap(value) == expectedLittle);
        VerifyOrQuit(LittleEndian::HostSwap(expectedLittle) == value);
        VerifyOrQuit(HostSwap<kBigEndian>(value) == expectedBig);
        VerifyOrQuit(HostSwap<kLittleEndian>(value) == expectedLittle);
    }

    for (uint64_t value : kTestValues64)
    {
        uint64_t expectedBig    = BigEndian::HostSwap64(value);
        uint64_t expectedLittle = LittleEndian::HostSwap64(value);

        VerifyOrQuit(BigEndian::HostSwap<uint64_t>(value) == expectedBig);
        VerifyOrQuit(BigEndian::HostSwap(value) == expectedBig);
        VerifyOrQuit(BigEndian::HostSwap(expectedBig) == value);
        VerifyOrQuit(LittleEndian::HostSwap<uint64_t>(value) == expectedLittle);
        VerifyOrQuit(LittleEndian::HostSwap(value) == expectedLittle);
        VerifyOrQuit(LittleEndian::HostSwap(expectedLittle) == value);
        VerifyOrQuit(HostSwap<kBigEndian>(value) == expectedBig);
        VerifyOrQuit(HostSwap<kLittleEndian>(value) == expectedLittle);
    }

    printf("TestHostSwap() passed\n");
}

template <typename UintType>
static void VerifyReadWrite(UintType aValue, const uint8_t *aExpectedBig, const uint8_t *aExpectedLittle)
{
    static constexpr uint8_t kSentinel = 0xaaU;

    uint8_t buffer[sizeof(UintType) + 2];

    memset(buffer, kSentinel, sizeof(buffer));
    BigEndian::Write<UintType>(aValue, buffer + 1);
    VerifyOrQuit(buffer[0] == kSentinel);
    VerifyOrQuit(buffer[sizeof(UintType) + 1] == kSentinel);
    VerifyOrQuit(memcmp(buffer + 1, aExpectedBig, sizeof(UintType)) == 0);
    VerifyOrQuit(BigEndian::Read<UintType>(buffer + 1) == aValue);

    memset(buffer, kSentinel, sizeof(buffer));
    BigEndian::Write(aValue, buffer + 1);
    VerifyOrQuit(memcmp(buffer + 1, aExpectedBig, sizeof(UintType)) == 0);

    memset(buffer, kSentinel, sizeof(buffer));
    LittleEndian::Write<UintType>(aValue, buffer + 1);
    VerifyOrQuit(buffer[0] == kSentinel);
    VerifyOrQuit(buffer[sizeof(UintType) + 1] == kSentinel);
    VerifyOrQuit(memcmp(buffer + 1, aExpectedLittle, sizeof(UintType)) == 0);
    VerifyOrQuit(LittleEndian::Read<UintType>(buffer + 1) == aValue);

    memset(buffer, kSentinel, sizeof(buffer));
    LittleEndian::Write(aValue, buffer + 1);
    VerifyOrQuit(memcmp(buffer + 1, aExpectedLittle, sizeof(UintType)) == 0);
}

void TestReadWrite(void)
{
    static constexpr uint8_t kBig8[]    = {0x5a};
    static constexpr uint8_t kLittle8[] = {0x5a};

    static constexpr uint8_t kBig16[]    = {0x12, 0x34};
    static constexpr uint8_t kLittle16[] = {0x34, 0x12};

    static constexpr uint8_t kBig32[]    = {0x12, 0x34, 0x56, 0x78};
    static constexpr uint8_t kLittle32[] = {0x78, 0x56, 0x34, 0x12};

    static constexpr uint8_t kBig64[]    = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    static constexpr uint8_t kLittle64[] = {0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01};

    static constexpr uint8_t kZero[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    static constexpr uint8_t kMax[8]  = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

    VerifyReadWrite<uint8_t>(0x5aU, kBig8, kLittle8);
    VerifyReadWrite<uint8_t>(0x00U, kZero, kZero);
    VerifyReadWrite<uint8_t>(0xffU, kMax, kMax);

    VerifyReadWrite<uint16_t>(0x1234U, kBig16, kLittle16);
    VerifyReadWrite<uint16_t>(0x0000U, kZero, kZero);
    VerifyReadWrite<uint16_t>(0xffffU, kMax, kMax);

    VerifyReadWrite<uint32_t>(0x12345678UL, kBig32, kLittle32);
    VerifyReadWrite<uint32_t>(0x00000000UL, kZero, kZero);
    VerifyReadWrite<uint32_t>(0xffffffffUL, kMax, kMax);

    VerifyReadWrite<uint64_t>(0x0123456789abcdefULL, kBig64, kLittle64);
    VerifyReadWrite<uint64_t>(0x0000000000000000ULL, kZero, kZero);
    VerifyReadWrite<uint64_t>(0xffffffffffffffffULL, kMax, kMax);

    printf("TestReadWrite() passed\n");
}

} // namespace ot

int main(void)
{
    ot::TestReverse32();
    ot::TestHostSwap();
    ot::TestReadWrite();

    printf("All tests passed\n");
    return 0;
}
