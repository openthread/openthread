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

#include "nexus_rf_fading.hpp"

#include <cmath>
#include <limits>

#include "common/code_utils.hpp"
#include "common/num_utils.hpp"
#include "common/numeric_limits.hpp"

namespace ot {
namespace Nexus {

static constexpr double kMinClipRssiDbm = -127.0;
static constexpr double kMaxClipRssiDbm = 127.0;

double AddSignalPowersDbm(double aPower1, double aPower2)
{
    double result;

    if (std::isnan(aPower1))
    {
        result = std::isnan(aPower2) ? kMinClipRssiDbm : aPower2;
    }
    else if (std::isnan(aPower2))
    {
        result = aPower1;
    }
    else if ((aPower1 > (aPower2 + 15.0)) || (aPower2 == -std::numeric_limits<double>::infinity()))
    {
        result = aPower1;
    }
    else if ((aPower2 > (aPower1 + 15.0)) || (aPower1 == -std::numeric_limits<double>::infinity()))
    {
        result = aPower2;
    }
    else
    {
        double maxPower = Max(aPower1, aPower2);
        double minPower = Min(aPower1, aPower2);

        if (!std::isfinite(maxPower))
        {
            result = maxPower;
        }
        else
        {
            result = maxPower + (10.0 * std::log10(1.0 + std::pow(10.0, (minPower - maxPower) / 10.0)));
        }
    }

    return result;
}

int8_t ClipRssiToInt8(double aRssi)
{
    int8_t result;

    if (std::isnan(aRssi) || (aRssi <= kMinClipRssiDbm))
    {
        result = static_cast<int8_t>(kMinClipRssiDbm);
    }
    else if (aRssi >= kMaxClipRssiDbm)
    {
        result = static_cast<int8_t>(kMaxClipRssiDbm);
    }
    else
    {
        result = static_cast<int8_t>(std::llround(aRssi));
    }

    return result;
}

FadingModel::FadingModel(uint64_t aSeed)
    : mSeed(aSeed)
    , mNowUs(0)
{
}

void FadingModel::Reset(uint64_t aSeed)
{
    mSeed  = aSeed;
    mNowUs = 0;
    mCache.clear();
}

void FadingModel::ClearCache(void) { mCache.clear(); }

void FadingModel::AdvanceTime(uint64_t aNowUs)
{
    if (mCache.size() > kMaxFadeCacheEntries)
    {
        mCache.clear();
    }

    mNowUs = aNowUs;
}

uint64_t FadingModel::QuantizeCoord(double aCoord, double aMeterPerUnit, int64_t aOffset, uint64_t aMask)
{
    static constexpr double kMaxScaledCoord = 1.0e15;

    uint64_t result = 0;
    double   scaled;

    VerifyOrExit(std::isfinite(aCoord) && std::isfinite(aMeterPerUnit));

    scaled = aCoord * aMeterPerUnit * 0.2;
    VerifyOrExit(!std::isnan(scaled));

    scaled = Clamp(scaled, -kMaxScaledCoord, kMaxScaledCoord);
    result = static_cast<uint64_t>(std::llround(scaled) + aOffset) & aMask;

exit:
    return result;
}

uint64_t FadingModel::CalcLinkUid(const Position &aSrc, const Position &aDst, double aMeterPerUnit)
{
    uint64_t x1       = QuantizeCoord(aSrc.mX, aMeterPerUnit, 2048, 0xFFFu);
    uint64_t y1       = QuantizeCoord(aSrc.mY, aMeterPerUnit, 2048, 0xFFFu);
    uint64_t z1       = QuantizeCoord(aSrc.mZ, aMeterPerUnit, 128, 0xFFu);
    uint64_t x2       = QuantizeCoord(aDst.mX, aMeterPerUnit, 2048, 0xFFFu);
    uint64_t y2       = QuantizeCoord(aDst.mY, aMeterPerUnit, 2048, 0xFFFu);
    uint64_t z2       = QuantizeCoord(aDst.mZ, aMeterPerUnit, 128, 0xFFu);
    bool     srcFirst = (x1 < x2) || ((x1 == x2) && (y1 < y2)) || ((x1 == x2) && (y1 == y2) && (z1 < z2));
    uint64_t xL       = srcFirst ? x1 : x2;
    uint64_t yL       = srcFirst ? y1 : y2;
    uint64_t zL       = srcFirst ? z1 : z2;
    uint64_t xR       = srcFirst ? x2 : x1;
    uint64_t yR       = srcFirst ? y2 : y1;
    uint64_t zR       = srcFirst ? z2 : z1;

    return xL | (yL << 12u) | (xR << 24u) | (yR << 36u) | (zL << 48u) | (zR << 56u);
}

uint64_t FadingModel::ComputeNextTvfChangeUs(uint64_t aNowUs, double aDeltaSec)
{
    static constexpr double kMaxDeltaUs = 1.0e18;

    uint64_t nextTime = NumericLimits<uint64_t>::kMax;
    double   deltaUs;

    VerifyOrExit(std::isfinite(aDeltaSec) && (aDeltaSec >= 0.0));

    deltaUs = aDeltaSec * 1.0e6;
    VerifyOrExit(std::isfinite(deltaUs) && (deltaUs <= kMaxDeltaUs));

    nextTime = AddSafely(aNowUs, static_cast<uint64_t>(deltaUs));

exit:
    return nextTime;
}

double FadingModel::ComputeFadingDb(const Position &aSrc, const Position &aDst, const Params &aParams)
{
    static constexpr double kMaxFadingSigmaDb = 1.0e6;

    uint64_t linkKey = mSeed + CalcLinkUid(aSrc, aDst, aParams.mMeterPerUnit);
    auto     it      = mCache.find(linkKey);
    double   total;

    if (it != mCache.end())
    {
        LinkFadeState &state = it->second;

        if ((state.mTvfSigmaDb > 0.0) && std::isfinite(aParams.mMeanTimeFadingChange) &&
            (aParams.mMeanTimeFadingChange > 0.0) && (mNowUs > state.mNextTvfChangeUs))
        {
            double deltaSec;

            state.mTvfDb           = state.mRng.NextGaussian() * state.mTvfSigmaDb;
            deltaSec               = state.mRng.NextExponential() * aParams.mMeanTimeFadingChange;
            state.mNextTvfChangeUs = ComputeNextTvfChangeUs(mNowUs, deltaSec);
        }

        total = state.mSfDb + state.mTvfDb;
        ExitNow();
    }

    {
        LinkFadeState state;
        double        sfSigma = (std::isfinite(aParams.mShadowFadingSigmaDb) && (aParams.mShadowFadingSigmaDb > 0.0))
                                    ? Min(aParams.mShadowFadingSigmaDb, kMaxFadingSigmaDb)
                                    : 0.0;
        double tvfSigmaMax    = (std::isfinite(aParams.mTimeFadingSigmaMaxDb) && (aParams.mTimeFadingSigmaMaxDb > 0.0))
                                    ? Min(aParams.mTimeFadingSigmaMaxDb, kMaxFadingSigmaDb)
                                    : 0.0;

        state.mRng.Seed(linkKey);
        state.mSfDb            = state.mRng.NextGaussian() * sfSigma;
        state.mTvfSigmaDb      = state.mRng.NextUnitDouble() * tvfSigmaMax;
        state.mTvfDb           = state.mRng.NextGaussian() * state.mTvfSigmaDb;
        state.mNextTvfChangeUs = 0;

        if ((state.mTvfSigmaDb > 0.0) && std::isfinite(aParams.mMeanTimeFadingChange) &&
            (aParams.mMeanTimeFadingChange > 0.0))
        {
            double deltaSec = state.mRng.NextExponential() * aParams.mMeanTimeFadingChange;

            state.mNextTvfChangeUs = ComputeNextTvfChangeUs(mNowUs, deltaSec);
        }

        total = state.mSfDb + state.mTvfDb;

        if (mCache.size() >= kMaxFadeCacheEntries)
        {
            mCache.clear();
        }

        mCache.emplace(linkKey, state);
    }

exit:
    return total;
}

} // namespace Nexus
} // namespace ot
