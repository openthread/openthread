/*
 *  Copyright (c) 2016, The OpenThread Authors.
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

#ifndef OT_UNIT_TEST_UTIL_HPP_
#define OT_UNIT_TEST_UTIL_HPP_

#include <stdint.h>

#include "test_util.h"

#include "common/non_copyable.hpp"
#include "crypto/storage.hpp"

/**
 * Prints the content of a given buffer to screen as a hex dump along with ASCII text translation.
 *
 * @param[in] aTextMessag    A text message to describe the buffer content (printed before the buffer content)
 * @param[in] aBuffer        A pointer to the buffer
 * @param[in] aBufferLength  Number of bytes in the buffer.
 */
void DumpBuffer(const char *aTextMessage, const uint8_t *aBuffer, uint16_t aBufferLength);

namespace ot {

/**
 * Represents a `Crypto::Key` created from raw key bytes for use in unit tests.
 *
 * When platform key references are enabled, the key bytes are imported as a volatile key which is destroyed when the
 * object goes out of scope. Otherwise, the key directly refers to the given key bytes.
 */
class TestCryptoKey : public Crypto::Key, private NonCopyable
{
public:
    /**
     * Initializes the `TestCryptoKey`.
     *
     * @param[in] aType        The key type (used only with platform key references).
     * @param[in] aAlgorithm   The key algorithm (used only with platform key references).
     * @param[in] aUsage       The key usage flags `OT_CRYPTO_KEY_USAGE_*` (used only with platform key references).
     * @param[in] aKey         A pointer to the key bytes.
     * @param[in] aKeyLength   The key length in bytes.
     */
    TestCryptoKey(otCryptoKeyType      aType,
                  otCryptoKeyAlgorithm aAlgorithm,
                  int                  aUsage,
                  const uint8_t       *aKey,
                  uint16_t             aKeyLength);

    ~TestCryptoKey(void);
};

} // namespace ot

#endif // OT_UNIT_TEST_UTIL_HPP_
