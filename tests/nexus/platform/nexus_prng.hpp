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

#ifndef OT_NEXUS_PLATFORM_NEXUS_PRNG_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_PRNG_HPP_

#include "openthread-core-config.h"

#include <stdint.h>

namespace ot {
namespace Nexus {

/**
 * Implements a cross-platform deterministic pseudo-random number generator (Xoshiro256** seeded via SplitMix64).
 */
class Prng
{
public:
    static constexpr uint64_t kDefaultSeed = 1; ///< Default PRNG seed.

    /**
     * Initializes the PRNG with a given seed.
     *
     * @param[in] aSeed  The initial 64-bit seed value.
     */
    explicit Prng(uint64_t aSeed = kDefaultSeed);

    /**
     * Reseeds the PRNG with a given seed.
     *
     * @param[in] aSeed  The 64-bit seed value.
     */
    void Seed(uint64_t aSeed);

    /**
     * Generates the next 64-bit pseudo-random unsigned integer.
     *
     * @returns The generated 64-bit unsigned integer.
     */
    uint64_t NextU64(void);

    /**
     * Generates the next 32-bit pseudo-random unsigned integer.
     *
     * @returns The generated 32-bit unsigned integer.
     */
    uint32_t NextU32(void);

    /**
     * Fills a buffer with deterministic pseudo-random bytes in an endian-independent order.
     *
     * @param[out] aBuffer  A pointer to the buffer to fill.
     * @param[in]  aLength  The number of bytes to write to @p aBuffer.
     */
    void Fill(uint8_t *aBuffer, uint16_t aLength);

    /**
     * Generates a uniformly distributed double-precision value in `[0.0, 1.0)` with 53-bit precision.
     *
     * @returns A deterministic pseudo-random value in `[0.0, 1.0)`.
     */
    double NextUnitDouble(void);

    /**
     * Generates a standard normal (Gaussian, mean 0, variance 1) sample using the Box-Muller transform.
     *
     * @returns A deterministic standard normal sample.
     */
    double NextGaussian(void);

    /**
     * Generates a standard exponential (rate 1, mean 1) sample.
     *
     * @returns A deterministic positive exponential sample.
     */
    double NextExponential(void);

private:
    static constexpr uint8_t kStateWordCount = 4;

    uint64_t mState[kStateWordCount];
    double   mSpareGauss;
    bool     mHasSpare;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_PRNG_HPP_
