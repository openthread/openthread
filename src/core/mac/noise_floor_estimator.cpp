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

/**
 * @file
 *   This file implements the noise floor estimator.
 */

#include "noise_floor_estimator.hpp"

#include "instance/instance.hpp"

namespace ot {
namespace Mac {

//---------------------------------------------------------------------------------------------------------------------
// NoiseFloorAverager

void NoiseFloorAverager::Reset(void)
{
    mAverage    = 0;
    mDeviation  = 0;
    mHasAverage = false;
}

void NoiseFloorAverager::Add(int8_t aRssi)
{
    int32_t sample;
    int32_t deviation;

    VerifyOrExit((aRssi != Radio::kInvalidRssi) && (aRssi >= kMinValidRssi));

    sample = static_cast<int32_t>(aRssi) * kTotalWeight;

    if (!mHasAverage)
    {
        mAverage    = sample;
        mDeviation  = 0;
        mHasAverage = true;
    }
    else
    {
        mAverage   = DivideByTotalWeight(mAverage * (kTotalWeight - kNewSampleWeight) + sample * kNewSampleWeight);
        deviation  = (mAverage >= sample) ? (mAverage - sample) : (sample - mAverage);
        mDeviation = DivideByTotalWeight(mDeviation * (kTotalWeight - kNewSampleWeight) + deviation * kNewSampleWeight);
    }

exit:
    return;
}

int32_t NoiseFloorAverager::DivideByTotalWeight(int32_t aValue)
{
    return (aValue >= 0) ? (aValue / kTotalWeight) : -((-aValue + kTotalWeight - 1) / kTotalWeight);
}

#if OPENTHREAD_CONFIG_MAC_NOISE_FLOOR_ESTIMATOR_ENABLE

//---------------------------------------------------------------------------------------------------------------------
// NoiseFloorEstimator

RegisterLogModule("NoiseFloor");

NoiseFloorEstimator::NoiseFloorEstimator(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mEnabled(true)
    , mTimer(aInstance)
{
}

void NoiseFloorEstimator::SetEnabled(bool aEnable)
{
    VerifyOrExit(mEnabled != aEnable);

    mEnabled = aEnable;
    LogInfo("%s", mEnabled ? "Enabled" : "Disabled");
    UpdateState();

exit:
    return;
}

int8_t NoiseFloorEstimator::GetNoiseFloor(void) const
{
    return mAverager.HasAverage() ? mAverager.GetAverage() : Get<Radio::Radio>().GetReceiveSensitivity();
}

Error NoiseFloorEstimator::GetDeviation(uint8_t &aDeviation) const
{
    Error error = kErrorNone;

    VerifyOrExit(mAverager.HasAverage(), error = kErrorInvalidState);
    aDeviation = mAverager.GetDeviation();

exit:
    return error;
}

void NoiseFloorEstimator::UpdateState(void)
{
    const Mle::Mle &mle = Get<Mle::Mle>();

    if (mEnabled && !mle.IsDisabled() && mle.IsRxOnWhenIdle() && (Get<SubMac>().GetRadioCaps() & Radio::kCapIdleRssi))
    {
        VerifyOrExit(!mTimer.IsRunning());
        mTimer.Start(kSampleInterval);
        LogInfo("Sampling started");
    }
    else
    {
        VerifyOrExit(mTimer.IsRunning() || mAverager.HasAverage());
        mTimer.Stop();
        mAverager.Reset();
        LogInfo("Sampling stopped, using receive sensitivity");
    }

exit:
    return;
}

void NoiseFloorEstimator::HandleNotifierEvents(Events aEvents)
{
    if (aEvents.Contains(kEventThreadChannelChanged))
    {
        mAverager.Reset();
    }

    if (aEvents.Contains(kEventThreadRoleChanged))
    {
        UpdateState();
    }
}

void NoiseFloorEstimator::HandleTimer(void)
{
    if (Get<Mac>().IsIdleAndReceivingOnPanChannel())
    {
        mAverager.Add(Get<Radio::Radio>().GetIdleRssi());
    }

    ScheduleNextSample();
}

void NoiseFloorEstimator::ScheduleNextSample(void)
{
    // Keep a steady cadence, but if this tick ran a full interval or more late (e.g. the main loop was blocked),
    // continue from now instead of firing the missed ticks back to back. Those would all read the same moment and
    // give it several samples' weight.

    TimeMilli now  = TimerMilli::GetNow();
    TimeMilli next = mTimer.GetFireTime() + kSampleInterval;

    if (next <= now)
    {
        next = now + kSampleInterval;
    }

    mTimer.FireAt(next);
}

#endif // OPENTHREAD_CONFIG_MAC_NOISE_FLOOR_ESTIMATOR_ENABLE

} // namespace Mac
} // namespace ot
