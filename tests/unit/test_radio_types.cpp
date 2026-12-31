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

#include "test_platform.h"

#include <openthread/config.h>

#include "test_util.h"
#include "common/numeric_limits.hpp"
#include "instance/instance.hpp"
#include "radio/radio.hpp"
#include "radio/radio_types.hpp"

namespace ot {
namespace Radio {

void TestClockAccuracy(void)
{
    ClockAccuracy first;
    ClockAccuracy second;

    first.Init();
    VerifyOrQuit(first.GetAccuracy() == ClockAccuracy::kWorstAccuracy);
    VerifyOrQuit(first.GetUncertainty() == ClockAccuracy::kWorstUncertainty);
    VerifyOrQuit(first.GetUncertaintyInUsec() == ClockAccuracy::kWorstUncertainty * ClockAccuracy::kUncertaintyUnit);

    first.Clear();
    VerifyOrQuit(first.GetAccuracy() == 0);
    VerifyOrQuit(first.GetUncertainty() == 0);
    VerifyOrQuit(first.GetUncertaintyInUsec() == 0);

    first.SetAccuracy(40);
    first.SetUncertainty(5);
    VerifyOrQuit(first.GetAccuracy() == 40);
    VerifyOrQuit(first.GetUncertainty() == 5);
    VerifyOrQuit(first.GetUncertaintyInUsec() == 50);

    second.Init(60, 15);
    VerifyOrQuit(second.GetAccuracy() == 60);
    VerifyOrQuit(second.GetUncertainty() == 15);
    VerifyOrQuit(second.GetUncertaintyInUsec() == 150);

    // Zero interval: returns combined uncertainty only.
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, 0) == 200);

    // Exact ppm division: (40 + 60) ppm over 1 s = 100 us, plus (5 + 15) * 10 = 200 us.
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, 1'000'000u) == 300);

    // Symmetry in first and second arguments.
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, 1'000'000u) ==
                 ClockAccuracy::DetermineTotalDrift(second, first, 1'000'000u));

    // Zero accuracy and uncertainty.
    first.Clear();
    second.Clear();
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, 0) == 0);
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, NumericLimits<uint32_t>::kMax) == 0);

    // Ceiling rounding for ppm drift.
    first.Init(1, 0);
    second.Init(0, 0);
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, 0) == 0);
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, 1) == 1);
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, 999'999u) == 1);
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, 1'000'000u) == 1);
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, 1'000'001u) == 2);

    // Combined accuracy and uncertainty exceeding `uint8_t` range.
    first.Init(200, 200);
    second.Init(200, 200);
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, 1'000'000u) == 4'400u);

    // Worst-case boundary: (255 + 255) = 510 ppm over `UINT32_MAX` us (4,294,967,295 us)
    // -> ceil(4294967295 * 510 / 1000000) = 2190434 us, plus 510 * 10 = 5100 us -> 2195534 us.
    first.Init();
    second.Init();
    VerifyOrQuit(ClockAccuracy::DetermineTotalDrift(first, second, NumericLimits<uint32_t>::kMax) == 2'195'534u);

    printf("TestClockAccuracy() passed\n");
}

#if OT_CONFIG_RADIO_TIME_ENABLE
void TestRadioClockAccuracy(void)
{
    Instance     *instance;
    ClockAccuracy local;
    ClockAccuracy peer;

    instance = testInitInstance();
    VerifyOrQuit(instance != nullptr);

    local = instance->Get<Radio>().GetClockAccuracy();
    VerifyOrQuit(local.GetAccuracy() == instance->Get<Radio>().GetCslAccuracy());
    VerifyOrQuit(local.GetUncertainty() == instance->Get<Radio>().GetCslUncertainty());

    peer.Init(50, 20);
    VerifyOrQuit(instance->Get<Radio>().DetermineTotalDrift(peer, 1'000'000u) ==
                 ClockAccuracy::DetermineTotalDrift(local, peer, 1'000'000u));

    testFreeInstance(instance);

    printf("TestRadioClockAccuracy() passed\n");
}
#endif

void TestIsTimeStrictlyBefore(void)
{
    VerifyOrQuit(IsTimeStrictlyBefore(0, 1));
    VerifyOrQuit(IsTimeStrictlyBefore(100, 200));
    VerifyOrQuit(!IsTimeStrictlyBefore(100, 100));
    VerifyOrQuit(!IsTimeStrictlyBefore(200, 100));

    // 32-bit rollover cases.
    VerifyOrQuit(IsTimeStrictlyBefore(0xffffffffu, 0));
    VerifyOrQuit(IsTimeStrictlyBefore(0xffffff00u, 0x100u));
    VerifyOrQuit(!IsTimeStrictlyBefore(0, 0xffffffffu));

    // Half-range boundary.
    VerifyOrQuit(IsTimeStrictlyBefore(0, 0x7fffffffu));
    VerifyOrQuit(!IsTimeStrictlyBefore(0, 0x80000001u));
    VerifyOrQuit(IsTimeStrictlyBefore(0x80000001u, 0));

    printf("TestIsTimeStrictlyBefore() passed\n");
}

} // namespace Radio
} // namespace ot

int main(void)
{
    ot::Radio::TestClockAccuracy();
#if OT_CONFIG_RADIO_TIME_ENABLE
    ot::Radio::TestRadioClockAccuracy();
#endif
    ot::Radio::TestIsTimeStrictlyBefore();

    printf("All tests passed\n");
    return 0;
}
