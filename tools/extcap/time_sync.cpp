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

#include "time_sync.hpp"

#include <algorithm>

#include <math.h>
#include <syslog.h>
#include <time.h>

#include "common/code_utils.hpp"

namespace ot {
namespace Extcap {

namespace {

uint64_t GetClockTimeUs(clockid_t aClockId)
{
    struct timespec now = {0, 0};

    clock_gettime(aClockId, &now);

    return static_cast<uint64_t>(now.tv_sec) * 1000000 + static_cast<uint64_t>(now.tv_nsec) / 1000;
}

} // namespace

const TimeSyncSample *SelectMinRttSample(const TimeSyncSample *aSamples, size_t aCount)
{
    const TimeSyncSample *best = nullptr;

    for (size_t i = 0; i < aCount; i++)
    {
        if ((best == nullptr) || (aSamples[i].mRttUs < best->mRttUs))
        {
            best = &aSamples[i];
        }
    }

    return best;
}

uint64_t GetMonotonicTimeUs(void) { return GetClockTimeUs(CLOCK_MONOTONIC); }

int64_t SampleEpochBiasUs(void)
{
    // Keep the reading with the shortest span (the least affected by preemption), skipping readings where
    // `CLOCK_REALTIME` stepped backwards.
    static constexpr uint8_t kNumReadings = 4;

    uint64_t bestSpanUs = UINT64_MAX;
    int64_t  biasUs     = 0;

    for (uint8_t i = 0; i < kNumReadings; i++)
    {
        uint64_t realTime0 = GetClockTimeUs(CLOCK_REALTIME);
        uint64_t monoTime  = GetClockTimeUs(CLOCK_MONOTONIC);
        uint64_t realTime1 = GetClockTimeUs(CLOCK_REALTIME);

        if ((realTime1 >= realTime0) && (realTime1 - realTime0 < bestSpanUs))
        {
            bestSpanUs = realTime1 - realTime0;
            biasUs     = static_cast<int64_t>(realTime0 + bestSpanUs / 2) - static_cast<int64_t>(monoTime);
        }
    }

    if (bestSpanUs == UINT64_MAX)
    {
        biasUs = static_cast<int64_t>(GetClockTimeUs(CLOCK_REALTIME)) - static_cast<int64_t>(GetMonotonicTimeUs());
    }

    return biasUs;
}

int64_t TimeSyncMapper::Segment::Map(uint64_t aRadioTimeUs) const
{
    // Unsigned subtraction (modulo 2^64) also handles a radio time older than the anchor. The rate correction is
    // computed separately so that the result keeps microsecond resolution regardless of the magnitude of the times.
    // The sum is computed modulo 2^64, so that a corrupt radio time cannot overflow.
    int64_t deltaUs     = static_cast<int64_t>(aRadioTimeUs - mAnchorRcpUs);
    int64_t slewDeltaUs = std::min(deltaUs, static_cast<int64_t>(kSlewHorizonUs));
    int64_t rateUs      = llround(static_cast<double>(deltaUs) * mDrift + static_cast<double>(slewDeltaUs) * mSlew);

    return static_cast<int64_t>(static_cast<uint64_t>(mAnchorMonoUs) + static_cast<uint64_t>(deltaUs) +
                                static_cast<uint64_t>(rateUs));
}

void TimeSyncMapper::Init(int64_t aEpochBiasUs)
{
    *this        = TimeSyncMapper();
    mEpochBiasUs = aEpochBiasUs;
}

bool TimeSyncMapper::UpdateSync(const TimeSyncSample &aSample)
{
    bool    accepted = false;
    int64_t predictedMonoUs;
    int64_t residualUs;
    int64_t elapsedUs;
    double  drift;
    double  slew;

    switch (mState)
    {
    case kStateLegacyFallback:
        ExitNow();

    case kStateUnsynced:
        syslog(LOG_INFO, "Time sync: anchored (rtt:%lluus)", static_cast<unsigned long long>(aSample.mRttUs));
        Anchor(aSample);
        ExitNow(accepted = true);

    case kStateSynced:
        break;
    }

    if ((aSample.mRcpTimeUs < mSegment.mAnchorRcpUs) || (aSample.mRcpTimeUs < mLastRadioTimeUs))
    {
        syslog(LOG_WARNING, "Time sync: RCP clock went backwards (RCP reset?), re-anchoring");
        Anchor(aSample);
        ExitNow(accepted = true);
    }

    if (aSample.mRttUs > 2 * mBaselineRttUs + kCongestionMarginUs)
    {
        if (++mCongestedBursts <= kMaxCongestedBursts)
        {
            syslog(LOG_INFO, "Time sync: discarded congested sample (rtt:%lluus, baseline:%lluus)",
                   static_cast<unsigned long long>(aSample.mRttUs), static_cast<unsigned long long>(mBaselineRttUs));
            ExitNow();
        }

        // The bus latency increased persistently, accept the sample and restart from its round-trip time.
        mBaselineRttUs = aSample.mRttUs;
    }

    mCongestedBursts = 0;

    if (aSample.mRttUs < mBaselineRttUs)
    {
        mBaselineRttUs = aSample.mRttUs;
    }

    predictedMonoUs = mSegment.Map(aSample.mRcpTimeUs);
    residualUs      = static_cast<int64_t>(aSample.mHostMonoUs) - predictedMonoUs;

    if ((residualUs > static_cast<int64_t>(kResetThresholdUs)) ||
        (residualUs < -static_cast<int64_t>(kResetThresholdUs)))
    {
        syslog(LOG_WARNING, "Time sync: RCP clock jumped by %lldus (RCP reset?), re-anchoring",
               static_cast<long long>(residualUs));
        Anchor(aSample);
        ExitNow(accepted = true);
    }

    // Estimate the RCP clock drift from the oldest sample in the window, and slew to correct the residual offset over
    // `kSlewHorizonUs` (the slew stops afterwards, so that the correction does not overshoot if the next sample is
    // late, e.g. after congested bursts).
    {
        const Observation &oldest = mObservations[(mObservationCount < kDriftWindowSize) ? 0 : mNextObservation];

        elapsedUs = static_cast<int64_t>(aSample.mRcpTimeUs - oldest.mRcpUs);
        drift     = (elapsedUs > 0)
                        ? static_cast<double>(static_cast<int64_t>(aSample.mHostMonoUs) - oldest.mMonoUs - elapsedUs) /
                          elapsedUs
                        : 0.0;
    }

    slew = static_cast<double>(residualUs) / kSlewHorizonUs;

    AddObservation(aSample);

    // Re-anchor at the predicted time, so that the mapping is continuous at the anchor.
    mPrevSegment           = mSegment;
    mHasPrevSegment        = true;
    mSegment.mAnchorRcpUs  = aSample.mRcpTimeUs;
    mSegment.mAnchorMonoUs = predictedMonoUs;
    mSegment.mDrift        = Clamp(drift, kMaxXtalDriftPpm);
    mSegment.mSlew         = Clamp(slew, kMaxSlewPpm);
    mFailedAnchors         = 0;

    syslog(LOG_INFO, "Time sync: residual:%lldus, rtt:%lluus, rate:%.2fppm", static_cast<long long>(residualUs),
           static_cast<unsigned long long>(aSample.mRttUs), GetRateOffsetPpm());

    accepted = true;

exit:
    return accepted;
}

void TimeSyncMapper::SetLegacyFallback(void)
{
    mState          = kStateLegacyFallback;
    mHasPrevSegment = false;
    mFrameAnchored  = false;
}

uint64_t TimeSyncMapper::Map(uint64_t aRadioTimeUs, uint64_t aNowMonoUs)
{
    int64_t nowMonoUs = static_cast<int64_t>(aNowMonoUs);
    int64_t monoUs    = nowMonoUs;

    if (aRadioTimeUs == 0)
    {
        // The RCP did not provide a timestamp
        ExitNow();
    }

    if (aRadioTimeUs < mLastRadioTimeUs)
    {
        syslog(LOG_WARNING, "Radio clock went backwards (RCP reset?), re-anchoring capture timestamps");
        HandleInconsistentFrame();
    }

    mLastRadioTimeUs = aRadioTimeUs;

    if (mState == kStateSynced)
    {
        const Segment &segment = (mHasPrevSegment && (aRadioTimeUs < mSegment.mAnchorRcpUs)) ? mPrevSegment : mSegment;

        monoUs = segment.Map(aRadioTimeUs);

        // A frame cannot be received after it is delivered (beyond the model error, bounded by the round-trip
        // time), nor long before.
        if ((monoUs > nowMonoUs + static_cast<int64_t>(std::max(kResetThresholdUs, mBaselineRttUs))) ||
            (monoUs < nowMonoUs - static_cast<int64_t>(kMaxFrameAgeUs)))
        {
            syslog(LOG_WARNING,
                   "Radio timestamp is %lldus off its delivery (RCP reset?), re-anchoring capture timestamps",
                   static_cast<long long>(monoUs - nowMonoUs));
            HandleInconsistentFrame();
        }
    }

    if (mState != kStateSynced)
    {
        // Anchor a constant offset on the first frame (so it includes that frame's delivery latency). Unsigned
        // arithmetic (modulo 2^64) also handles a negative offset.
        if (!mFrameAnchored)
        {
            mFrameOffsetUs = aNowMonoUs - aRadioTimeUs;
            mFrameAnchored = true;
        }

        monoUs = static_cast<int64_t>(aRadioTimeUs + mFrameOffsetUs);
    }

exit:
    return static_cast<uint64_t>(monoUs + mEpochBiasUs);
}

uint64_t TimeSyncMapper::GetNextSyncTimeUs(void) const
{
    return (mState == kStateLegacyFallback) ? UINT64_MAX : mNextSyncMonoUs;
}

void TimeSyncMapper::Anchor(const TimeSyncSample &aSample)
{
    mState                 = kStateSynced;
    mSegment.mAnchorRcpUs  = aSample.mRcpTimeUs;
    mSegment.mAnchorMonoUs = static_cast<int64_t>(aSample.mHostMonoUs);
    mSegment.mDrift        = 0.0;
    mSegment.mSlew         = 0.0;
    mHasPrevSegment        = false;
    mBaselineRttUs         = aSample.mRttUs;
    mCongestedBursts       = 0;
    mObservationCount      = 0;
    mNextObservation       = 0;
    AddObservation(aSample);

    // The RCP clock may have been reset, frames are checked against the new anchor from now on.
    mLastRadioTimeUs = 0;
}

void TimeSyncMapper::AddObservation(const TimeSyncSample &aSample)
{
    mObservations[mNextObservation].mRcpUs  = aSample.mRcpTimeUs;
    mObservations[mNextObservation].mMonoUs = static_cast<int64_t>(aSample.mHostMonoUs);
    mNextObservation                        = (mNextObservation + 1) % kDriftWindowSize;

    if (mObservationCount < kDriftWindowSize)
    {
        mObservationCount++;
    }
}

void TimeSyncMapper::HandleInconsistentFrame(void)
{
    mFrameAnchored = false;

    VerifyOrExit(mState == kStateSynced);

    // Frame timestamps that are repeatedly inconsistent, without any accepted update in between, indicate that the
    // RCP time does not match them (e.g. the RCP reports them in a different clock domain), rather than RCP resets.
    if (++mFailedAnchors >= kMaxFailedAnchors)
    {
        syslog(LOG_WARNING, "RCP time does not match radio timestamps, using first-frame anchored capture timestamps");
        SetLegacyFallback();
        ExitNow();
    }

    mState          = kStateUnsynced;
    mHasPrevSegment = false;
    mNextSyncMonoUs = 0;

exit:
    return;
}

double TimeSyncMapper::Clamp(double aValue, uint32_t aMaxPpm)
{
    double limit = aMaxPpm * 1e-6;

    return (aValue > limit) ? limit : ((aValue < -limit) ? -limit : aValue);
}

} // namespace Extcap
} // namespace ot
