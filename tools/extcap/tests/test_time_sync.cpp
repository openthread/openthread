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
#include <stdint.h>
#include <stdio.h>

#include "test_util.h"
#include "time_sync.hpp"

namespace ot {
namespace Extcap {

static constexpr int64_t  kEpochBiasUs = 1700000000000000; // Offset from the host monotonic clock to the epoch.
static constexpr uint64_t kHostStartUs = 1000000000;       // Host monotonic time when the capture starts.
static constexpr uint64_t kIntervalUs  = TimeSyncMapper::kSyncIntervalUs;

// Simulates an RCP whose clock runs at a fractional rate offset from the host monotonic clock.
class SimRcp
{
public:
    SimRcp(uint64_t aStartRcpUs, double aPpm)
        : mStartRcpUs(aStartRcpUs)
        , mPpm(aPpm)
    {
    }

    uint64_t GetRcpTimeUs(uint64_t aHostMonoUs) const
    {
        uint64_t elapsedUs = aHostMonoUs - kHostStartUs;

        return mStartRcpUs + elapsedUs + static_cast<uint64_t>(llround(elapsedUs * mPpm * 1e-6));
    }

    // Returns a sample taken at `aHostMonoUs`, whose midpoint is off by `aErrorUs` (e.g. due to asymmetric delays).
    TimeSyncSample GetSample(uint64_t aHostMonoUs, int64_t aErrorUs, uint64_t aRttUs) const
    {
        TimeSyncSample sample;

        sample.mRcpTimeUs  = GetRcpTimeUs(aHostMonoUs);
        sample.mHostMonoUs = static_cast<uint64_t>(static_cast<int64_t>(aHostMonoUs) + aErrorUs);
        sample.mRttUs      = aRttUs;

        return sample;
    }

private:
    uint64_t mStartRcpUs;
    double   mPpm;
};

// A deterministic pseudo-random error in [-aMaxUs, aMaxUs].
static int64_t NextErrorUs(uint32_t &aState, int64_t aMaxUs)
{
    aState = aState * 1664525 + 1013904223;

    return static_cast<int64_t>((aState >> 8) % static_cast<uint32_t>(2 * aMaxUs + 1)) - aMaxUs;
}

static uint64_t ToEpoch(uint64_t aHostMonoUs) { return aHostMonoUs + kEpochBiasUs; }

static int64_t ToHostMono(uint64_t aEpochTimeUs) { return static_cast<int64_t>(aEpochTimeUs) - kEpochBiasUs; }

// Verifies that consecutive mapped frames never step: the mapping strictly increases and preserves the inter-frame
// time measured by the RCP to within the maximum rate offset (plus rounding).
class ContinuityChecker
{
public:
    void Check(uint64_t aRadioTimeUs, uint64_t aMappedUs)
    {
        if (mHasLast)
        {
            uint64_t radioDeltaUs  = aRadioTimeUs - mLastRadioTimeUs;
            int64_t  mappedDeltaUs = static_cast<int64_t>(aMappedUs - mLastMappedUs);
            double   maxErrorUs    = radioDeltaUs * TimeSyncMapper::kMaxTotalRatePpm * 1e-6 + 1;

            VerifyOrQuit(mappedDeltaUs > 0);
            VerifyOrQuit(fabs(static_cast<double>(mappedDeltaUs) - static_cast<double>(radioDeltaUs)) <= maxErrorUs);
        }

        mHasLast         = true;
        mLastRadioTimeUs = aRadioTimeUs;
        mLastMappedUs    = aMappedUs;
    }

private:
    bool     mHasLast{false};
    uint64_t mLastRadioTimeUs{0};
    uint64_t mLastMappedUs{0};
};

void TestSelectMinRttSample(void)
{
    const TimeSyncSample samples[] = {{100, 1000, 900}, {200, 2000, 300}, {300, 3000, 700}, {400, 4000, 300}};

    VerifyOrQuit(SelectMinRttSample(samples, 0) == nullptr);
    VerifyOrQuit(SelectMinRttSample(samples, 1) == &samples[0]);
    VerifyOrQuit(SelectMinRttSample(samples, 3) == &samples[1]);
    // The first of equal minimum round-trip times is selected.
    VerifyOrQuit(SelectMinRttSample(samples, 4) == &samples[1]);

    printf("TestSelectMinRttSample() passed\n");
}

void TestLegacyFallback(void)
{
    TimeSyncMapper mapper;

    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(!mapper.IsSynced());
    VerifyOrQuit(!mapper.IsLegacyFallback());
    VerifyOrQuit(mapper.GetNextSyncTimeUs() == 0);

    // Until synchronized, the first frame anchors a constant offset to its delivery time.
    VerifyOrQuit(mapper.Map(5000, kHostStartUs) == ToEpoch(kHostStartUs));
    VerifyOrQuit(mapper.Map(6000, kHostStartUs + 9999) == ToEpoch(kHostStartUs + 1000));

    mapper.SetLegacyFallback();
    VerifyOrQuit(mapper.IsLegacyFallback());
    VerifyOrQuit(!mapper.IsSynced());
    VerifyOrQuit(mapper.GetNextSyncTimeUs() == UINT64_MAX);
    VerifyOrQuit(!mapper.UpdateSync({7000, kHostStartUs, 500}));
    VerifyOrQuit(mapper.IsLegacyFallback());

    // A frame without a timestamp is stamped with its delivery time.
    VerifyOrQuit(mapper.Map(0, kHostStartUs + 123) == ToEpoch(kHostStartUs + 123));

    VerifyOrQuit(mapper.Map(8000, kHostStartUs + 50) == ToEpoch(kHostStartUs + 50));
    VerifyOrQuit(mapper.Map(8192, kHostStartUs + 7777) == ToEpoch(kHostStartUs + 242));

    // The radio clock went backwards (RCP reset), re-anchor.
    VerifyOrQuit(mapper.Map(100, kHostStartUs + 900000) == ToEpoch(kHostStartUs + 900000));
    VerifyOrQuit(mapper.Map(150, kHostStartUs + 999999) == ToEpoch(kHostStartUs + 900050));

    // A negative offset (radio time ahead of the host time) is handled with unsigned arithmetic.
    mapper.Init(0);
    mapper.SetLegacyFallback();
    VerifyOrQuit(mapper.Map(UINT64_C(0xf000000000000000), 1000) == 1000);
    VerifyOrQuit(mapper.Map(UINT64_C(0xf000000000000010), 1000) == 1016);

    printf("TestLegacyFallback() passed\n");
}

void TestStartupAnchor(void)
{
    TimeSyncMapper mapper;

    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync({50000, kHostStartUs, 800}));
    VerifyOrQuit(mapper.IsSynced());
    VerifyOrQuit(mapper.GetRateOffsetPpm() == 0.0);

    VerifyOrQuit(mapper.Map(50000, kHostStartUs) == ToEpoch(kHostStartUs));
    VerifyOrQuit(mapper.Map(51234, kHostStartUs + 2000) == ToEpoch(kHostStartUs + 1234));
    VerifyOrQuit(mapper.Map(0, kHostStartUs + 5) == ToEpoch(kHostStartUs + 5));

    // Frames older than the anchor (e.g. received during a slow burst) are not mistaken for an RCP reset.
    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync({200000, kHostStartUs, 30000}));
    VerifyOrQuit(mapper.Map(120000, kHostStartUs) == ToEpoch(kHostStartUs - 80000));
    VerifyOrQuit(mapper.Map(199000, kHostStartUs) == ToEpoch(kHostStartUs - 1000));
    VerifyOrQuit(mapper.IsSynced());

    mapper.ScheduleNextSync(kHostStartUs);
    VerifyOrQuit(mapper.GetNextSyncTimeUs() == kHostStartUs + kIntervalUs);

    printf("TestStartupAnchor() passed\n");
}

static void VerifyDriftTracking(double aPpm)
{
    static constexpr uint64_t kFrameIntervalUs = 7919; // Frames every ~8 ms.
    static constexpr uint64_t kDeliveryUs      = 200;  // Delay from frame reception to delivery.
    static constexpr uint64_t kDurationUs      = 3600ull * 1000000;
    static constexpr uint64_t kSettleUs        = 300ull * 1000000;
    static constexpr int64_t  kMaxErrorUs      = 300;

    SimRcp            rcp(123456789, aPpm);
    TimeSyncMapper    mapper;
    ContinuityChecker checker;
    uint32_t          random   = 1;
    uint64_t          nextSync = kHostStartUs;
    int64_t           maxError = 0;
    double            expected = (1 / (1 + aPpm * 1e-6) - 1) * 1e6;

    mapper.Init(kEpochBiasUs);

    for (uint64_t now = kHostStartUs; now < kHostStartUs + kDurationUs; now += kFrameIntervalUs)
    {
        uint64_t radioTimeUs;
        uint64_t mappedUs;
        int64_t  errorUs;

        if (now >= nextSync)
        {
            VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, NextErrorUs(random, 100), 1000)));
            nextSync = now + kIntervalUs;
        }

        radioTimeUs = rcp.GetRcpTimeUs(now);
        mappedUs    = mapper.Map(radioTimeUs, now + kDeliveryUs);
        checker.Check(radioTimeUs, mappedUs);

        errorUs = ToHostMono(mappedUs) - static_cast<int64_t>(now);
        errorUs = errorUs < 0 ? -errorUs : errorUs;

        if ((now >= kHostStartUs + kSettleUs) && (errorUs > maxError))
        {
            maxError = errorUs;
        }
    }

    printf("  drift:%+.1fppm, rate:%+.2fppm (expected %+.2fppm), max error:%lldus\n", aPpm, mapper.GetRateOffsetPpm(),
           expected, static_cast<long long>(maxError));

    VerifyOrQuit(mapper.IsSynced());
    VerifyOrQuit(maxError <= kMaxErrorUs);
    VerifyOrQuit(fabs(mapper.GetRateOffsetPpm() - expected) < 5.0);
}

void TestDriftTracking(void)
{
    VerifyDriftTracking(40);
    VerifyDriftTracking(-40);
    VerifyDriftTracking(0);

    printf("TestDriftTracking() passed\n");
}

void TestSmoothSlew(void)
{
    // An offset of 20 ms (e.g. a poor startup sample) is corrected smoothly, without any step.
    static constexpr int64_t  kOffsetUs        = 20000;
    static constexpr uint64_t kFrameIntervalUs = 1000;
    static constexpr uint64_t kDurationUs      = 1200ull * 1000000;

    SimRcp            rcp(0x80000000, 25);
    TimeSyncMapper    mapper;
    ContinuityChecker checker;
    uint64_t          nextSync = kHostStartUs + kIntervalUs;
    int64_t           errorUs  = 0;

    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(kHostStartUs, kOffsetUs, 1000)));

    for (uint64_t now = kHostStartUs; now < kHostStartUs + kDurationUs; now += kFrameIntervalUs)
    {
        uint64_t radioTimeUs = rcp.GetRcpTimeUs(now);
        uint64_t mappedUs;

        if (now >= nextSync)
        {
            // The mapping is continuous at the new anchor.
            uint64_t before = mapper.Map(radioTimeUs, now);

            VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 0, 1000)));
            VerifyOrQuit(mapper.Map(radioTimeUs, now) == before);
            VerifyOrQuit(fabs(mapper.GetRateOffsetPpm()) <= TimeSyncMapper::kMaxTotalRatePpm);
            nextSync = now + kIntervalUs;
        }

        mappedUs = mapper.Map(radioTimeUs, now);
        checker.Check(radioTimeUs, mappedUs);
        errorUs = ToHostMono(mappedUs) - static_cast<int64_t>(now);
    }

    printf("  initial error:%lldus, final error:%lldus\n", static_cast<long long>(kOffsetUs),
           static_cast<long long>(errorUs));
    VerifyOrQuit(mapper.IsSynced());
    VerifyOrQuit((errorUs > -50) && (errorUs < 50));

    printf("TestSmoothSlew() passed\n");
}

void TestSlewStopsAfterHorizon(void)
{
    // The offset correction only applies for `kSlewHorizonUs` after the anchor, so a late next sample (e.g. after
    // discarded congested bursts) does not overshoot.
    SimRcp         rcp(5000000, 0);
    TimeSyncMapper mapper;
    uint64_t       now = kHostStartUs;
    uint64_t       anchorRcpUs;

    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 0, 1000)));
    now += kIntervalUs;
    anchorRcpUs = rcp.GetRcpTimeUs(now);

    // A residual of 1500 us over 30 s: 50 ppm drift estimate and 50 ppm slew. The model is anchored at the predicted
    // time (which is `now` here).
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 1500, 1000)));
    VerifyOrQuit(fabs(mapper.GetRateOffsetPpm() - 100) < 1e-6);

    VerifyOrQuit(mapper.Map(anchorRcpUs + 10000000, now + 10000000) == ToEpoch(now + 10000000 + 500 + 500));
    VerifyOrQuit(mapper.Map(anchorRcpUs + kIntervalUs, now + kIntervalUs) == ToEpoch(now + kIntervalUs + 1500 + 1500));
    VerifyOrQuit(mapper.Map(anchorRcpUs + 3 * kIntervalUs, now + 3 * kIntervalUs) ==
                 ToEpoch(now + 3 * kIntervalUs + 4500 + 1500));

    printf("TestSlewStopsAfterHorizon() passed\n");
}

void TestFramesOlderThanAnchor(void)
{
    // Frames received during a burst may be older than the new anchor. They are mapped with the previous segment,
    // so that the mapping does not go backwards.
    SimRcp         rcp(1000000, -60);
    TimeSyncMapper mapper;
    uint64_t       now = kHostStartUs;
    uint64_t       radioTimeUs;
    uint64_t       before;
    uint64_t       older;
    uint64_t       justBefore;

    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 0, 1000)));
    now += kIntervalUs;
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 0, 1000)));
    now += kIntervalUs;

    radioTimeUs = rcp.GetRcpTimeUs(now);
    older       = mapper.Map(radioTimeUs - 20000, now);
    before      = mapper.Map(radioTimeUs - 10000, now);

    // A large offset changes the rate significantly.
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 10000, 1000)));
    VerifyOrQuit(fabs(mapper.GetRateOffsetPpm()) > 100);

    // Mapping is stateful (a radio time older than the previous one indicates an RCP reset), so map in order.
    VerifyOrQuit(mapper.Map(radioTimeUs - 10000, now) == before);
    VerifyOrQuit(mapper.Map(radioTimeUs - 5000, now) > before);
    justBefore = mapper.Map(radioTimeUs - 1, now);
    VerifyOrQuit(mapper.Map(radioTimeUs, now) > justBefore);
    VerifyOrQuit(older < before);
    VerifyOrQuit(mapper.IsSynced());

    printf("TestFramesOlderThanAnchor() passed\n");
}

void TestCongestionRejection(void)
{
    SimRcp         rcp(42, 10);
    TimeSyncMapper mapper;
    uint64_t       now = kHostStartUs;
    uint64_t       radioTimeUs;
    uint64_t       before;
    double         rate;

    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 0, 1000)));
    now += kIntervalUs;
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 0, 1000)));

    // A congested sample (round-trip time above `2 * 1000 + 2000`) with a large error is discarded.
    now += kIntervalUs;
    radioTimeUs = rcp.GetRcpTimeUs(now);
    before      = mapper.Map(radioTimeUs, now);
    rate        = mapper.GetRateOffsetPpm();

    VerifyOrQuit(!mapper.UpdateSync(rcp.GetSample(now, 2000, 4001)));
    VerifyOrQuit(mapper.Map(radioTimeUs, now) == before);
    VerifyOrQuit(mapper.GetRateOffsetPpm() == rate);
    VerifyOrQuit(mapper.IsSynced());

    // A sample at the threshold is accepted.
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 0, 4000)));

    // A lower round-trip time lowers the baseline.
    now += kIntervalUs;
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 0, 500)));
    now += kIntervalUs;
    VerifyOrQuit(!mapper.UpdateSync(rcp.GetSample(now, 0, 3001)));

    // After `kMaxCongestedBursts` consecutive congested bursts, the bus latency increased persistently.
    for (uint8_t i = 1; i < TimeSyncMapper::kMaxCongestedBursts; i++)
    {
        now += kIntervalUs;
        VerifyOrQuit(!mapper.UpdateSync(rcp.GetSample(now, 0, 8000)));
    }

    now += kIntervalUs;
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 0, 8000)));

    // The baseline restarted from the accepted round-trip time.
    now += kIntervalUs;
    VerifyOrQuit(mapper.UpdateSync(rcp.GetSample(now, 0, 9000)));
    now += kIntervalUs;
    VerifyOrQuit(!mapper.UpdateSync(rcp.GetSample(now, 0, 18001)));

    printf("TestCongestionRejection() passed\n");
}

void TestResetReanchor(void)
{
    TimeSyncMapper mapper;
    uint64_t       now = kHostStartUs;

    // The RCP time of a sample went backwards (RCP reset): re-anchor on the sample.
    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync({90000000, now, 1000}));
    VerifyOrQuit(mapper.Map(90001000, now + 1000) == ToEpoch(now + 1000));
    now += kIntervalUs;
    VerifyOrQuit(mapper.UpdateSync({90000000 + kIntervalUs, now, 1000}));
    now += 5000000;
    VerifyOrQuit(mapper.UpdateSync({3000, now, 9000}));
    VerifyOrQuit(mapper.IsSynced());
    VerifyOrQuit(mapper.GetRateOffsetPpm() == 0.0);
    VerifyOrQuit(mapper.Map(3000, now) == ToEpoch(now));
    VerifyOrQuit(mapper.Map(4000, now + 1000) == ToEpoch(now + 1000));

    // The residual of a sample exceeds `kResetThresholdUs` (RCP clock jumped forward): re-anchor on the sample.
    now += kIntervalUs;
    VerifyOrQuit(mapper.UpdateSync({3000 + kIntervalUs + 60000, now, 1000}));
    VerifyOrQuit(mapper.GetRateOffsetPpm() == 0.0);
    VerifyOrQuit(mapper.Map(3000 + kIntervalUs + 60000, now) == ToEpoch(now));

    // A residual just below the threshold is slewed (at the maximum rate).
    now += kIntervalUs;
    VerifyOrQuit(mapper.UpdateSync({3000 + 2 * kIntervalUs + 60000 - 49000, now, 1000}));
    VerifyOrQuit(mapper.IsSynced());
    VerifyOrQuit(fabs(mapper.GetRateOffsetPpm() - TimeSyncMapper::kMaxTotalRatePpm) < 1e-6);

    // A frame timestamp went backwards (RCP reset or 32-bit wrap): fall back to the first-frame anchor and request
    // an immediate burst.
    mapper.Init(kEpochBiasUs);
    now = kHostStartUs;
    VerifyOrQuit(mapper.UpdateSync({0xfffff000, now, 1000}));
    mapper.ScheduleNextSync(now);
    VerifyOrQuit(mapper.Map(0xfffffff0, now + 0xff0) == ToEpoch(now + 0xff0));
    VerifyOrQuit(mapper.Map(0x10, now + 0x1000) == ToEpoch(now + 0x1000));
    VerifyOrQuit(!mapper.IsSynced());
    VerifyOrQuit(!mapper.IsLegacyFallback());
    VerifyOrQuit(mapper.GetNextSyncTimeUs() == 0);
    VerifyOrQuit(mapper.Map(0x20, now + 0x1005) == ToEpoch(now + 0x1010));

    // The fresh burst re-anchors the clock model.
    now += 0x2000;
    VerifyOrQuit(mapper.UpdateSync({0x30, now, 1000}));
    VerifyOrQuit(mapper.IsSynced());
    VerifyOrQuit(mapper.Map(0x40, now + 0x10) == ToEpoch(now + 0x10));

    printf("TestResetReanchor() passed\n");
}

void TestDeliveryTimeCheck(void)
{
    static constexpr uint64_t kRcpUs = 10000000;

    TimeSyncMapper mapper;
    uint64_t       now = kHostStartUs;

    // A frame cannot be received more than `kResetThresholdUs` after it is delivered.
    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync({kRcpUs, now, 1000}));
    VerifyOrQuit(mapper.Map(kRcpUs + 100000, now + 100000 - TimeSyncMapper::kResetThresholdUs) ==
                 ToEpoch(now + 100000));
    VerifyOrQuit(mapper.IsSynced());
    VerifyOrQuit(mapper.Map(kRcpUs + 200000, now + 200000 - TimeSyncMapper::kResetThresholdUs - 1) ==
                 ToEpoch(now + 200000 - TimeSyncMapper::kResetThresholdUs - 1));
    VerifyOrQuit(!mapper.IsSynced());
    VerifyOrQuit(mapper.GetNextSyncTimeUs() == 0);

    // Nor more than `kMaxFrameAgeUs` before it is delivered.
    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync({kRcpUs, now, 1000}));
    VerifyOrQuit(mapper.Map(kRcpUs + 1000, now + 1000 + TimeSyncMapper::kMaxFrameAgeUs) == ToEpoch(now + 1000));
    VerifyOrQuit(mapper.IsSynced());
    VerifyOrQuit(mapper.Map(kRcpUs + 2000, now + 2000 + TimeSyncMapper::kMaxFrameAgeUs + 1) ==
                 ToEpoch(now + 2000 + TimeSyncMapper::kMaxFrameAgeUs + 1));
    VerifyOrQuit(!mapper.IsSynced());

    // With a slow bus, the margin is the baseline round-trip time (the model error is up to half of it).
    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync({kRcpUs, now, 200000}));
    VerifyOrQuit(mapper.Map(kRcpUs + 300000, now + 200000) == ToEpoch(now + 300000));
    VerifyOrQuit(mapper.IsSynced());

    // A corrupt radio time far from the anchor (mapped modulo 2^64) is detected.
    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync({kRcpUs, now, 1000}));
    VerifyOrQuit(mapper.Map(kRcpUs + (UINT64_C(1) << 63), now) == ToEpoch(now));
    VerifyOrQuit(!mapper.IsSynced());

    printf("TestDeliveryTimeCheck() passed\n");
}

void TestMismatchedRcpTime(void)
{
    // An RCP whose `SPINEL_PROP_RCP_TIMESTAMP` time does not match its frame timestamps (e.g. 64-bit RCP time and
    // 32-bit frame timestamps after a wrap) would otherwise re-anchor on every frame.
    static constexpr uint64_t kRcpUs = UINT64_C(0x123400000000);

    TimeSyncMapper mapper;
    uint64_t       now = kHostStartUs;

    mapper.Init(kEpochBiasUs);

    for (uint8_t i = 0; i < TimeSyncMapper::kMaxFailedAnchors; i++)
    {
        VerifyOrQuit(!mapper.IsLegacyFallback());
        VerifyOrQuit(mapper.UpdateSync({kRcpUs + now, now, 1000}));
        now += 1000;
        VerifyOrQuit(mapper.Map(now & 0xffffffff, now) == ToEpoch(now));
        VerifyOrQuit(!mapper.IsSynced());
        now += 1000;
    }

    VerifyOrQuit(mapper.IsLegacyFallback());
    VerifyOrQuit(mapper.GetNextSyncTimeUs() == UINT64_MAX);
    VerifyOrQuit(mapper.Map((now & 0xffffffff) + 500, now + 9999) == ToEpoch(now + 500));

    // Occasional RCP resets between accepted updates do not disable the clock model.
    mapper.Init(kEpochBiasUs);
    now = kHostStartUs;

    for (uint8_t i = 0; i < 2 * TimeSyncMapper::kMaxFailedAnchors; i++)
    {
        VerifyOrQuit(mapper.UpdateSync({kRcpUs + now, now, 1000}));
        now += kIntervalUs;
        VerifyOrQuit(mapper.UpdateSync({kRcpUs + now, now, 1000}));
        VerifyOrQuit(mapper.Map(1000, now) == ToEpoch(now));
        VerifyOrQuit(!mapper.IsSynced());
        VerifyOrQuit(!mapper.IsLegacyFallback());
    }

    // An accepted update clears the failed anchors, even if the model was re-anchored by a sample since then.
    mapper.Init(kEpochBiasUs);
    now = kHostStartUs;

    for (uint8_t i = 0; i < TimeSyncMapper::kMaxFailedAnchors - 1; i++)
    {
        VerifyOrQuit(mapper.UpdateSync({kRcpUs + now, now, 1000}));
        VerifyOrQuit(mapper.Map(1000, now) == ToEpoch(now));
        VerifyOrQuit(!mapper.IsSynced());
    }

    VerifyOrQuit(mapper.UpdateSync({kRcpUs + now, now, 1000}));
    now += kIntervalUs;
    VerifyOrQuit(mapper.UpdateSync({kRcpUs + now, now, 1000}));
    now += kIntervalUs;
    VerifyOrQuit(mapper.UpdateSync({kRcpUs, now, 1000})); // RCP reset: re-anchors on the sample.
    VerifyOrQuit(mapper.IsSynced());
    VerifyOrQuit(mapper.Map(1000, now) == ToEpoch(now));
    VerifyOrQuit(!mapper.IsSynced());
    VerifyOrQuit(!mapper.IsLegacyFallback());

    printf("TestMismatchedRcpTime() passed\n");
}

void Test64BitArithmetic(void)
{
    // Times beyond the 53-bit mantissa of a double keep microsecond resolution.
    static constexpr uint64_t kRcpTimeUs  = (UINT64_C(1) << 60) + 1;
    static constexpr uint64_t kHostTimeUs = (UINT64_C(1) << 61) + 3;

    TimeSyncMapper mapper;

    mapper.Init(-static_cast<int64_t>(UINT64_C(1) << 61));
    VerifyOrQuit(mapper.UpdateSync({kRcpTimeUs, kHostTimeUs, 1000}));
    VerifyOrQuit(mapper.Map(kRcpTimeUs + 1, kHostTimeUs + 1) == 4);
    VerifyOrQuit(mapper.Map(kRcpTimeUs + 7, kHostTimeUs + 7) == 10);

    // A long interval (100 days) after an update with a -10 ppm drift and a -10 ppm slew. The model is anchored at
    // the predicted time.
    VerifyOrQuit(mapper.UpdateSync({kRcpTimeUs + kIntervalUs, kHostTimeUs + kIntervalUs - 300, 1000}));
    VerifyOrQuit(fabs(mapper.GetRateOffsetPpm() + 20) < 1e-6);
    {
        uint64_t elapsedUs  = 100ull * 24 * 3600 * 1000000;
        double   rate       = -300.0 / kIntervalUs;
        double   expectedUs = kIntervalUs + static_cast<double>(elapsedUs) * (1 + rate) + kIntervalUs * rate;
        uint64_t mappedUs =
            mapper.Map(kRcpTimeUs + kIntervalUs + elapsedUs, kHostTimeUs + static_cast<uint64_t>(llround(expectedUs)));

        VerifyOrQuit(fabs(static_cast<double>(mappedUs) - 3 - expectedUs) <= 1.0);
        VerifyOrQuit(mapper.IsSynced());
    }

    // Radio times near the top of the 64-bit range.
    mapper.Init(kEpochBiasUs);
    VerifyOrQuit(mapper.UpdateSync({UINT64_MAX - 1000, kHostStartUs, 1000}));
    VerifyOrQuit(mapper.Map(UINT64_MAX - 10, kHostStartUs + 990) == ToEpoch(kHostStartUs + 990));

    printf("Test64BitArithmetic() passed\n");
}

} // namespace Extcap
} // namespace ot

int main(void)
{
    ot::Extcap::TestSelectMinRttSample();
    ot::Extcap::TestLegacyFallback();
    ot::Extcap::TestStartupAnchor();
    ot::Extcap::TestDriftTracking();
    ot::Extcap::TestSmoothSlew();
    ot::Extcap::TestSlewStopsAfterHorizon();
    ot::Extcap::TestFramesOlderThanAnchor();
    ot::Extcap::TestCongestionRejection();
    ot::Extcap::TestResetReanchor();
    ot::Extcap::TestDeliveryTimeCheck();
    ot::Extcap::TestMismatchedRcpTime();
    ot::Extcap::Test64BitArithmetic();

    printf("All tests passed\n");
    return 0;
}
