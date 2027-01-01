/*
 *  Copyright (c) 2027, The OpenThread Authors.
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

/**
 * @file
 *   This file implements comparing secret values in constant time.
 */

#include "constant_time.hpp"

namespace ot {
namespace Crypto {

bool CompareBytesInConstantTime(const void *aFirst, const void *aSecond, uint16_t aLength)
{
    // `volatile` keeps the compiler from leaving the loop early.

    const volatile uint8_t *first  = reinterpret_cast<const volatile uint8_t *>(aFirst);
    const volatile uint8_t *second = reinterpret_cast<const volatile uint8_t *>(aSecond);
    uint8_t                 diff   = 0;

    for (uint16_t i = 0; i < aLength; i++)
    {
        // The two `volatile` reads are separate statements, since their
        // order within one expression is undefined.

        uint8_t firstByte  = first[i];
        uint8_t secondByte = second[i];

        diff |= firstByte ^ secondByte;
    }

    return diff == 0;
}

} // namespace Crypto
} // namespace ot
