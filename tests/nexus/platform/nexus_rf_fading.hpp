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

#ifndef OT_NEXUS_PLATFORM_NEXUS_RF_FADING_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_RF_FADING_HPP_

#include "openthread-core-config.h"

#include <unordered_map>

#include <stddef.h>
#include <stdint.h>

#include "nexus_prng.hpp"
#include "nexus_spatial_index.hpp"

namespace ot {
namespace Nexus {

/**
 * Adds two RF signal powers expressed in dBm using linear power summation.
 *
 * @param[in] aPower1  The first signal power in dBm.
 * @param[in] aPower2  The second signal power in dBm.
 *
 * @returns The combined signal power in dBm.
 */
double AddSignalPowersDbm(double aPower1, double aPower2);

/**
 * Clips and rounds a floating-point RSSI value (dBm) into an `int8_t` in `[-127, 127]`.
 *
 * Non-finite `NaN` values and values below `-127.0` are mapped to `-127`; values above `127.0` are mapped to `127`.
 *
 * @param[in] aRssi  The RSSI value in dBm.
 *
 * @returns The clipped and rounded RSSI value in `[-127, 127]`.
 */
int8_t ClipRssiToInt8(double aRssi);

/**
 * Implements symmetric position-dependent Shadow Fading (SF) and Time-Variant Fading (TVF).
 */
class FadingModel
{
public:
    static constexpr size_t kMaxFadeCacheEntries = 500000; ///< Maximum cached link fading entries before clearing.

    /**
     * Holds the fading parameters used by `ComputeFadingDb()`.
     */
    struct Params
    {
        double mMeterPerUnit         = 0.10; ///< Distance scale in meters per simulation unit.
        double mShadowFadingSigmaDb  = 0.0;  ///< Shadow fading standard deviation in dB.
        double mTimeFadingSigmaMaxDb = 0.0;  ///< Maximum time-variant fading standard deviation in dB.
        double mMeanTimeFadingChange = 0.0;  ///< Mean interval between time-variant fading updates in seconds.
    };

    /**
     * Initializes the fading model with a given seed.
     *
     * @param[in] aSeed  The initial 64-bit seed value.
     */
    explicit FadingModel(uint64_t aSeed = Prng::kDefaultSeed);

    /**
     * Resets the fading model seed, timestamp, and link cache.
     *
     * @param[in] aSeed  The new 64-bit seed value.
     */
    void Reset(uint64_t aSeed);

    /**
     * Clears all cached per-link fading state.
     */
    void ClearCache(void);

    /**
     * Advances the model timestamp and enforces the link cache size limit.
     *
     * @param[in] aNowUs  The current simulation time in microseconds.
     */
    void AdvanceTime(uint64_t aNowUs);

    /**
     * Computes symmetric combined shadow and time-variant fading loss (in dB) between two 3D positions.
     *
     * @param[in] aSrc     The transmitter 3D position.
     * @param[in] aDst     The receiver 3D position.
     * @param[in] aParams  The fading parameters.
     *
     * @returns The combined fading loss in dB.
     */
    double ComputeFadingDb(const Position &aSrc, const Position &aDst, const Params &aParams);

    /**
     * Returns the number of currently cached link fading entries.
     *
     * @returns The link cache entry count.
     */
    size_t GetCacheSize(void) const { return mCache.size(); }

private:
    struct LinkFadeState
    {
        Prng     mRng{Prng::kDefaultSeed};
        double   mSfDb            = 0.0;
        double   mTvfSigmaDb      = 0.0;
        double   mTvfDb           = 0.0;
        uint64_t mNextTvfChangeUs = 0;
    };

    static uint64_t QuantizeCoord(double aCoord, double aMeterPerUnit, int64_t aOffset, uint64_t aMask);
    static uint64_t CalcLinkUid(const Position &aSrc, const Position &aDst, double aMeterPerUnit);
    static uint64_t ComputeNextTvfChangeUs(uint64_t aNowUs, double aDeltaSec);

    uint64_t                                    mSeed;
    uint64_t                                    mNowUs;
    std::unordered_map<uint64_t, LinkFadeState> mCache;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_RF_FADING_HPP_
