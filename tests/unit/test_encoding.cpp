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

} // namespace ot

int main(void)
{
    ot::TestReverse32();

    printf("All tests passed\n");
    return 0;
}
