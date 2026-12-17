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

#ifndef OT_EXTCAP_TIME_SYNC_HPP_
#define OT_EXTCAP_TIME_SYNC_HPP_

#include <stddef.h>
#include <stdint.h>

namespace ot {
namespace Extcap {

/**
 * Represents one observation of the RCP clock against the host `CLOCK_MONOTONIC` clock.
 *
 * The host sends a request at `T0` and receives the RCP's time `T1'` in the response at `T2`. Assuming symmetric
 * delays, `T1'` corresponds to the host time `T0 + (T2 - T0) / 2`, with an error of at most `(T2 - T0) / 2`.
 */
struct TimeSyncSample
{
    uint64_t mRcpTimeUs;  ///< The RCP time `T1'` (in microseconds).
    uint64_t mHostMonoUs; ///< The host `CLOCK_MONOTONIC` time `T0 + (T2 - T0) / 2` (in microseconds).
    uint64_t mRttUs;      ///< The round-trip time `T2 - T0` (in microseconds).
};

/**
 * Selects the sample with the minimum round-trip time from a burst of samples.
 *
 * The minimum round-trip time sample is the one least affected by bus latency (e.g. USB polling or the latency
 * timer of a USB-UART bridge), so it bounds the error best.
 *
 * @param[in] aSamples  An array of samples.
 * @param[in] aCount    The number of samples in @p aSamples.
 *
 * @returns A pointer to the sample with the minimum round-trip time, or `nullptr` if @p aCount is zero.
 */
const TimeSyncSample *SelectMinRttSample(const TimeSyncSample *aSamples, size_t aCount);

/**
 * Returns the current host `CLOCK_MONOTONIC` time (in microseconds).
 */
uint64_t GetMonotonicTimeUs(void);

/**
 * Samples the offset from the host `CLOCK_MONOTONIC` clock to the host `CLOCK_REALTIME` clock.
 *
 * Both clocks are read back to back so that `ot-extcap` processes started on the same host share the same offset
 * (to within a microsecond).
 *
 * @returns The offset (in microseconds) to add to a `CLOCK_MONOTONIC` time to get the time since the Unix epoch.
 */
int64_t SampleEpochBiasUs(void);

/**
 * Maps RCP radio timestamps to microseconds since the Unix epoch, as expected by PCAPNG.
 *
 * Samples of the RCP clock taken against the host `CLOCK_MONOTONIC` clock (see `UpdateSync()`) drive a linear clock
 * model: `mono = M0 + dR + round(dR * drift + min(dR, kSlewHorizonUs) * slew)`, where `dR` is the RCP time elapsed
 * since the anchor `(R0, M0)`, `drift` is the estimated fractional rate offset of the RCP clock, and `slew` corrects
 * the residual offset over `kSlewHorizonUs`. All `ot-extcap` processes on a host map to the same host clock, so frames
 * captured by different RCPs are aligned.
 *
 * Each accepted sample re-anchors the model at the time predicted for the sample, so the mapping is continuous across
 * updates and, as the rate offset is bounded by `kMaxTotalRatePpm`, it preserves the inter-frame timing measured by
 * the RCP to within 200 ppm.
 *
 * Until the first sample, and with RCPs that do not support `SPINEL_PROP_RCP_TIMESTAMP`, a constant offset anchored
 * on the first received frame is used instead.
 *
 * The model is re-anchored (with a step) if the RCP clock goes backwards (e.g. after an RCP reset, or when an RCP
 * reporting 32-bit timestamps wraps around), or if a frame timestamp is inconsistent with the time the frame was
 * delivered. If frame timestamps are repeatedly inconsistent with the RCP time right after anchoring (e.g. the RCP
 * reports them in a different clock domain), the first-frame anchor is used instead.
 */
class TimeSyncMapper
{
public:
    static constexpr uint8_t  kStartupMaxProbes      = 16;       ///< Max probes in the startup burst.
    static constexpr uint64_t kStartupMaxDurationUs  = 100000;   ///< Max duration of the startup burst.
    static constexpr uint8_t  kMinProbes             = 4;        ///< Min probes in a burst (regardless of duration).
    static constexpr uint8_t  kPeriodicMaxProbes     = 8;        ///< Max probes in a periodic burst.
    static constexpr uint64_t kPeriodicMaxDurationUs = 50000;    ///< Max duration of a periodic burst.
    static constexpr uint64_t kSyncIntervalUs        = 30000000; ///< Interval between periodic bursts.
    static constexpr uint32_t kMaxXtalDriftPpm       = 100;      ///< Max tracked RCP clock drift.
    static constexpr uint32_t kMaxSlewPpm            = 100;      ///< Max rate used to correct the offset.
    static constexpr uint32_t kMaxTotalRatePpm       = kMaxXtalDriftPpm + kMaxSlewPpm; ///< Max total rate offset.
    static constexpr uint64_t kSlewHorizonUs         = 30000000; ///< Time over which an offset is corrected.
    static constexpr uint64_t kResetThresholdUs      = 50000;    ///< Offset beyond which the model is re-anchored.
    static constexpr uint64_t kMaxFrameAgeUs         = 5000000;  ///< Max time between frame reception and delivery.
    static constexpr uint64_t kCongestionMarginUs    = 2000;     ///< Margin of the congested round-trip time.
    static constexpr uint8_t  kMaxCongestedBursts    = 4;        ///< Consecutive congested bursts before accepting.
    static constexpr uint8_t  kDriftWindowSize       = 10;       ///< Number of samples used to estimate the drift.
    static constexpr uint8_t  kMaxFailedAnchors      = 3; ///< Failed anchors before using the first-frame anchor.

    /**
     * Initializes the mapper.
     *
     * @param[in] aEpochBiasUs  The offset from `CLOCK_MONOTONIC` to the Unix epoch (see `SampleEpochBiasUs()`).
     */
    void Init(int64_t aEpochBiasUs);

    /**
     * Updates the clock model with the minimum round-trip time sample of a burst.
     *
     * A sample whose round-trip time exceeds `2 * baseline + kCongestionMarginUs`, where the baseline is the minimum
     * round-trip time accepted since the model was anchored, indicates a congested bus and is discarded, unless the
     * previous `kMaxCongestedBursts` samples were also discarded (the bus latency has then increased persistently,
     * and the baseline is reset).
     *
     * @param[in] aSample  The sample.
     *
     * @retval TRUE   The sample was accepted.
     * @retval FALSE  The sample was discarded.
     */
    bool UpdateSync(const TimeSyncSample &aSample);

    /**
     * Stops using the clock model, because time sync is disabled or unusable (e.g. the RCP does not support
     * `SPINEL_PROP_RCP_TIMESTAMP`).
     *
     * The mapper then uses a constant offset anchored on the first received frame, and no burst is due.
     */
    void SetLegacyFallback(void);

    /**
     * Maps an RCP radio timestamp to microseconds since the Unix epoch.
     *
     * When the clock model is synchronized, the mapped time is checked against @p aNowMonoUs: a frame cannot be
     * received after it is delivered, nor long before.
     *
     * @param[in] aRadioTimeUs  The radio timestamp (in microseconds), or 0 if the RCP did not provide one.
     * @param[in] aNowMonoUs    The current host `CLOCK_MONOTONIC` time (in microseconds), i.e. the time the frame is
     *                          delivered. It is used when @p aRadioTimeUs is 0 or the clock model is not synchronized.
     *
     * @returns The time (in microseconds since the Unix epoch).
     */
    uint64_t Map(uint64_t aRadioTimeUs, uint64_t aNowMonoUs);

    /**
     * Indicates whether the clock model is synchronized.
     *
     * @retval TRUE   The clock model is synchronized.
     * @retval FALSE  The clock model is not synchronized.
     */
    bool IsSynced(void) const { return mState == kStateSynced; }

    /**
     * Indicates whether the mapper uses the legacy first-frame anchor instead of the clock model (see
     * `SetLegacyFallback()`).
     *
     * @retval TRUE   The mapper uses the legacy first-frame anchor.
     * @retval FALSE  The mapper uses (or will use) the clock model.
     */
    bool IsLegacyFallback(void) const { return mState == kStateLegacyFallback; }

    /**
     * Returns the current rate offset of the clock model at its anchor (in ppm), including the slew.
     *
     * @returns The rate offset (in ppm).
     */
    double GetRateOffsetPpm(void) const { return (mSegment.mDrift + mSegment.mSlew) * 1e6; }

    /**
     * Returns the host `CLOCK_MONOTONIC` time at which the next burst is due (in microseconds).
     *
     * A burst is due immediately after a frame timestamp shows that the RCP clock went backwards or is inconsistent.
     *
     * @returns The host `CLOCK_MONOTONIC` time at which the next burst is due, or `UINT64_MAX` if none is due.
     */
    uint64_t GetNextSyncTimeUs(void) const;

    /**
     * Schedules the next burst `kSyncIntervalUs` after the end of a burst.
     *
     * @param[in] aNowMonoUs  The current host `CLOCK_MONOTONIC` time (in microseconds).
     */
    void ScheduleNextSync(uint64_t aNowMonoUs) { mNextSyncMonoUs = aNowMonoUs + kSyncIntervalUs; }

private:
    enum State : uint8_t
    {
        kStateUnsynced,
        kStateSynced,
        kStateLegacyFallback,
    };

    // A segment of the piecewise-linear clock model:
    // `mono = mAnchorMonoUs + dR + round(dR * mDrift + min(dR, kSlewHorizonUs) * mSlew)`.
    struct Segment
    {
        int64_t Map(uint64_t aRadioTimeUs) const;

        uint64_t mAnchorRcpUs;
        int64_t  mAnchorMonoUs;
        double   mDrift;
        double   mSlew;
    };

    // A sample of the RCP clock against the host clock.
    struct Observation
    {
        uint64_t mRcpUs;
        int64_t  mMonoUs;
    };

    void Anchor(const TimeSyncSample &aSample);
    void HandleInconsistentFrame(void);
    void AddObservation(const TimeSyncSample &aSample);

    static double Clamp(double aValue, uint32_t aMaxPpm);

    State    mState{kStateUnsynced};
    int64_t  mEpochBiasUs{0};
    uint64_t mNextSyncMonoUs{0};
    uint64_t mLastRadioTimeUs{0};
    uint8_t  mFailedAnchors{0};

    // First-frame anchor, used when the clock model is not synchronized.
    bool     mFrameAnchored{false};
    uint64_t mFrameOffsetUs{0};

    // Clock model. Frames older than the current segment's anchor (e.g. received during a burst) are mapped with the
    // previous segment, which meets the current segment at its anchor.
    Segment  mSegment{0, 0, 0.0, 0.0};
    Segment  mPrevSegment{0, 0, 0.0, 0.0};
    bool     mHasPrevSegment{false};
    uint64_t mBaselineRttUs{0};
    uint8_t  mCongestedBursts{0};

    // The last accepted samples (a ring buffer), the drift is estimated from the oldest one. The longer the interval,
    // the smaller the error, while a bounded window tracks drift changes (e.g. with temperature) and drops samples
    // with large errors.
    Observation mObservations[kDriftWindowSize];
    uint8_t     mObservationCount{0};
    uint8_t     mNextObservation{0};
};

} // namespace Extcap
} // namespace ot

#endif // OT_EXTCAP_TIME_SYNC_HPP_
