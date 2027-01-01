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
 *   This file includes definitions for comparing secret values in constant time.
 */

#ifndef OT_CORE_CRYPTO_CONSTANT_TIME_HPP_
#define OT_CORE_CRYPTO_CONSTANT_TIME_HPP_

#include "openthread-core-config.h"

#include <stdint.h>

namespace ot {
namespace Crypto {

/**
 * @addtogroup core-security
 *
 * @{
 */

/**
 * Compares two byte arrays in constant time.
 *
 * The time this function takes depends on @p aLength only. Unlike with `memcmp()`, it does not tell how many of the
 * first bytes are the same. It is intended for message integrity codes and other values that a peer must not be able
 * to guess byte by byte.
 *
 * @param[in] aFirst   A pointer to the first byte array.
 * @param[in] aSecond  A pointer to the second byte array.
 * @param[in] aLength  The number of bytes to compare.
 *
 * @retval TRUE   The two byte arrays are the same.
 * @retval FALSE  The two byte arrays are different.
 */
bool CompareBytesInConstantTime(const void *aFirst, const void *aSecond, uint16_t aLength);

/**
 * @}
 */

} // namespace Crypto
} // namespace ot

#endif // OT_CORE_CRYPTO_CONSTANT_TIME_HPP_
