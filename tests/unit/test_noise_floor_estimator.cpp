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

#include <math.h>
#include <stdio.h>

#include "test_platform.h"
#include "test_util.h"

#include "instance/instance.hpp"
#include "mac/noise_floor_estimator.hpp"
#include "radio/radio.hpp"

namespace ot {

using Mac::NoiseFloorAverager;

// Weight of each new sample as a fraction, as configured.
static const double kAlpha = OPENTHREAD_CONFIG_MAC_NOISE_FLOOR_ESTIMATOR_SAMPLE_WEIGHT / 256.0;

// Each update rounds down to 1/256 dB, so the internal average can lag the ideal filter by up to 1/weight dB.
static const double kMaxUpdateLag = 1.0 / OPENTHREAD_CONFIG_MAC_NOISE_FLOOR_ESTIMATOR_SAMPLE_WEIGHT;

void TestNoAverageUntilValidSample(void)
{
    NoiseFloorAverager averager;

    printf("TestNoAverageUntilValidSample\n");

    VerifyOrQuit(!averager.HasAverage());

    // Readings a radio reports when it cannot measure must never become (or move) the noise floor.
    averager.Add(Radio::kInvalidRssi);
    averager.Add(-127);
    averager.Add(-128);
    VerifyOrQuit(!averager.HasAverage());

    averager.Add(NoiseFloorAverager::kMinValidRssi);
    VerifyOrQuit(averager.HasAverage());
    VerifyOrQuit(averager.GetAverage() == NoiseFloorAverager::kMinValidRssi);
}

void TestFirstSampleIsAdopted(void)
{
    NoiseFloorAverager averager;

    printf("TestFirstSampleIsAdopted\n");

    // The first sample is used outright, not filtered against a seed, so the link margin is right from the
    // first sample instead of drifting in from the receive sensitivity over the filter's settling time.
    averager.Add(-75);
    VerifyOrQuit(averager.GetAverage() == -75);

    // A constant input holds the average exactly.
    for (uint16_t i = 0; i < 500; i++)
    {
        averager.Add(-75);
    }

    VerifyOrQuit(averager.GetAverage() == -75);

    // Invalid samples leave the average unchanged.
    averager.Add(Radio::kInvalidRssi);
    averager.Add(-128);
    VerifyOrQuit(averager.GetAverage() == -75);
}

void TestStepResponse(void)
{
    // At the default sample interval and weight (250 msec, 7/256), the average should cover 90% of a step in about
    // 21 seconds and 99% in about 42 seconds: slow enough to ride out bursts of traffic, fast enough to track a change
    // in the interference level within a minute.

    static constexpr int8_t   kStart   = -100;
    static constexpr int8_t   kEnd     = -80;
    static constexpr uint16_t kSamples = 400;

    NoiseFloorAverager averager;

    printf("TestStepResponse\n");

    averager.Add(kStart);

    for (uint16_t n = 1; n <= kSamples; n++)
    {
        double expected;
        int    average;

        averager.Add(kEnd);
        average  = averager.GetAverage();
        expected = kEnd + (kStart - kEnd) * pow(1.0 - kAlpha, n);

        // Rounding is always downward, so the reported average is never above the ideal filter output. It is at most
        // 1 dB (rounding to a whole dBm) plus the update lag below it.
        VerifyOrQuit(average <= expected + 1e-9, "average above ideal filter");
        VerifyOrQuit(average >= expected - 1.0 - kMaxUpdateLag - 1e-9, "average too far below ideal filter");
    }

    // After a rise the internal average settles just under the new level, so a constant -80 dBm reads -81 dBm.
    VerifyOrQuit(averager.GetAverage() == kEnd - 1);

    // A fall settles exactly on the new level.
    for (uint16_t n = 0; n < kSamples; n++)
    {
        averager.Add(kStart);
    }

    VerifyOrQuit(averager.GetAverage() == kStart);
}

void TestAverageRoundsDown(void)
{
    NoiseFloorAverager averager;

    printf("TestAverageRoundsDown\n");

    // An average of just above -100 dBm reports -100, not -99: rounding is toward negative infinity, not toward
    // zero, so a fractional estimate never raises the noise floor.
    averager.Add(-100);
    averager.Add(-99);
    VerifyOrQuit(averager.GetAverage() == -100);
}

void TestDeviation(void)
{
    NoiseFloorAverager averager;

    printf("TestDeviation\n");

    // A single sample, or a steady channel, has no spread.
    averager.Add(-85);
    VerifyOrQuit(averager.GetDeviation() == 0);

    for (uint16_t i = 0; i < 500; i++)
    {
        averager.Add(-85);
    }

    VerifyOrQuit(averager.GetDeviation() == 0);

    // Samples alternating 5 dB either side of -85 dBm: the estimate stays at the centre and the deviation reports the
    // 5 dB spread (rounded down, and less the small ripple of the estimate toward each sample).
    for (uint16_t i = 0; i < 500; i++)
    {
        averager.Add((i % 2 == 0) ? -80 : -90);
    }

    VerifyOrQuit(averager.GetAverage() >= -86 && averager.GetAverage() <= -85);
    VerifyOrQuit(averager.GetDeviation() >= 4 && averager.GetDeviation() <= 5);

    // Invalid samples leave the deviation unchanged.
    {
        uint8_t deviation = averager.GetDeviation();

        averager.Add(Radio::kInvalidRssi);
        averager.Add(-128);
        VerifyOrQuit(averager.GetDeviation() == deviation);
    }

    // Tracking the deviation never moves the estimate: the same samples give the same average as before.
    {
        NoiseFloorAverager other;

        other.Add(-85);

        for (uint16_t i = 0; i < 500; i++)
        {
            other.Add(-85);
        }

        for (uint16_t i = 0; i < 500; i++)
        {
            other.Add((i % 2 == 0) ? -80 : -90);
        }

        VerifyOrQuit(other.GetAverage() == averager.GetAverage());
    }

    // A reset clears the deviation along with the average.
    averager.Reset();
    averager.Add(-60);
    VerifyOrQuit(averager.GetDeviation() == 0);
}

void TestIdleRssiDefault(void)
{
    // This test platform implements `otPlatRadioGetRssi()` but not `otPlatRadioGetIdleRssi()`. A platform that has
    // not opted in must never feed the estimator, because its ordinary RSSI may include frames being received, so the
    // default idle RSSI is invalid and the noise floor stays at the receive sensitivity.

    Instance *instance = testInitInstance();

    printf("TestIdleRssiDefault\n");

    VerifyOrQuit(instance != nullptr);
    VerifyOrQuit(instance->Get<Radio::Radio>().GetRssi() != Radio::kInvalidRssi);
    VerifyOrQuit(instance->Get<Radio::Radio>().GetIdleRssi() == Radio::kInvalidRssi);

#if OPENTHREAD_CONFIG_MAC_NOISE_FLOOR_ESTIMATOR_ENABLE
    VerifyOrQuit(instance->Get<Mac::NoiseFloorEstimator>().GetNoiseFloor() ==
                 instance->Get<Radio::Radio>().GetReceiveSensitivity());
#endif

    testFreeInstance(instance);
}

void TestReset(void)
{
    NoiseFloorAverager averager;

    printf("TestReset\n");

    averager.Add(-60);
    averager.Reset();
    VerifyOrQuit(!averager.HasAverage());

    // After a reset (e.g. on a channel change) the next sample is adopted outright, with no memory of the old channel.
    averager.Add(-95);
    VerifyOrQuit(averager.GetAverage() == -95);
}

} // namespace ot

int main(void)
{
    ot::TestNoAverageUntilValidSample();
    ot::TestFirstSampleIsAdopted();
    ot::TestStepResponse();
    ot::TestAverageRoundsDown();
    ot::TestDeviation();
    ot::TestReset();
    ot::TestIdleRssiDefault();

    printf("\nAll tests passed\n");
    return 0;
}
