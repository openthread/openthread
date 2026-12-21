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
 *   This file includes definitions for the noise floor estimator.
 */

#ifndef OT_CORE_MAC_NOISE_FLOOR_ESTIMATOR_HPP_
#define OT_CORE_MAC_NOISE_FLOOR_ESTIMATOR_HPP_

#include "openthread-core-config.h"

#include <stdint.h>

#include "common/locator.hpp"
#include "common/non_copyable.hpp"
#include "common/notifier.hpp"
#include "common/timer.hpp"

namespace ot {
namespace Mac {

/**
 * Maintains a running average, in dBm, of channel RSSI samples.
 *
 * The average is a single-pole filter over the sample values in dB, kept in fixed point with 8 fractional bits. Each
 * new sample gets a weight of `OPENTHREAD_CONFIG_MAC_NOISE_FLOOR_ESTIMATOR_SAMPLE_WEIGHT` out of 256. The first valid
 * sample after a reset is adopted as the average outright, so the average never starts from an arbitrary seed.
 *
 * It also tracks the average deviation of the samples from the average, using the same weights, as a diagnostic.
 *
 * Every update and the reported value round toward negative infinity. The internal average can therefore settle up to
 * 1/weight dB below a rising input, and the reported value can be up to about 1 dB below the ideal filter output; it
 * is never above it.
 */
class NoiseFloorAverager
{
public:
    static constexpr int8_t kMinValidRssi = -126; ///< Samples below this value (in dBm) are discarded.

    /**
     * Initializes the averager with no average.
     */
    NoiseFloorAverager(void) { Reset(); }

    /**
     * Clears the average.
     */
    void Reset(void);

    /**
     * Indicates whether an average is available, i.e., whether a valid sample was added since the last reset.
     *
     * @retval TRUE   An average is available.
     * @retval FALSE  No average is available.
     */
    bool HasAverage(void) const { return mHasAverage; }

    /**
     * Adds an RSSI sample to the average.
     *
     * A sample equal to `Radio::kInvalidRssi` or below `kMinValidRssi` is discarded.
     *
     * @param[in] aRssi  The RSSI sample in dBm.
     */
    void Add(int8_t aRssi);

    /**
     * Gets the current average, rounded down to a whole dBm.
     *
     * MUST be used only when `HasAverage()` returns TRUE.
     *
     * @returns The current average in dBm.
     */
    int8_t GetAverage(void) const { return static_cast<int8_t>(DivideByTotalWeight(mAverage)); }

    /**
     * Gets the average deviation of the samples from the average, rounded down to a whole dB.
     *
     * Each sample's absolute difference from the updated average is folded into a running average with the same
     * weights as the average itself. The first sample after a reset gives a deviation of 0.
     *
     * MUST be used only when `HasAverage()` returns TRUE.
     *
     * @returns The average deviation in dB.
     */
    uint8_t GetDeviation(void) const { return static_cast<uint8_t>(DivideByTotalWeight(mDeviation)); }

private:
    static constexpr int32_t kTotalWeight     = 256;
    static constexpr int32_t kNewSampleWeight = OPENTHREAD_CONFIG_MAC_NOISE_FLOOR_ESTIMATOR_SAMPLE_WEIGHT;

    static_assert((kNewSampleWeight > 0) && (kNewSampleWeight < kTotalWeight),
                  "OPENTHREAD_CONFIG_MAC_NOISE_FLOOR_ESTIMATOR_SAMPLE_WEIGHT must be in the range [1, 255]");

    // Divides by `kTotalWeight`, rounding toward negative infinity.
    static int32_t DivideByTotalWeight(int32_t aValue);

    int32_t mAverage;   // In units of 1/256 dBm.
    int32_t mDeviation; // In units of 1/256 dB.
    bool    mHasAverage;
};

#if OPENTHREAD_CONFIG_MAC_NOISE_FLOOR_ESTIMATOR_ENABLE

/**
 * Estimates the noise floor on the operating channel from periodic RSSI samples.
 *
 * The estimator samples only while the device is attached or attaching with its receiver on when idle, and only while
 * the MAC is idle and receiving on the PAN channel. Changing the PAN channel restarts the average.
 *
 * Samples come from `otPlatRadioGetIdleRssi()`, which excludes frames the radio is receiving or transmitting. On a
 * platform that does not implement it, every sample is invalid, so no estimate is made and the receive sensitivity is
 * used as the noise floor.
 */
class NoiseFloorEstimator : public InstanceLocator, private NonCopyable
{
    friend class ot::Notifier;

public:
    /**
     * Initializes the noise floor estimator.
     *
     * @param[in] aInstance  A reference to the OpenThread instance.
     */
    explicit NoiseFloorEstimator(Instance &aInstance);

    /**
     * Indicates whether the noise floor estimator is enabled.
     *
     * @retval TRUE   The estimator is enabled.
     * @retval FALSE  The estimator is disabled.
     */
    bool IsEnabled(void) const { return mEnabled; }

    /**
     * Enables or disables the noise floor estimator.
     *
     * Disabling the estimator discards its average, so the receive sensitivity is used as the noise floor.
     *
     * @param[in] aEnable  TRUE to enable, FALSE to disable.
     */
    void SetEnabled(bool aEnable);

    /**
     * Gets the noise floor.
     *
     * @returns The averaged channel RSSI in dBm when available, otherwise the radio receive sensitivity.
     */
    int8_t GetNoiseFloor(void) const;

    /**
     * Gets the average deviation of the RSSI samples from the noise floor estimate.
     *
     * This is a diagnostic only. It does not affect the noise floor.
     *
     * @param[out] aDeviation  A reference to output the deviation in dB.
     *
     * @retval kErrorNone          Successfully retrieved the deviation.
     * @retval kErrorInvalidState  There is no estimate (estimator disabled or stopped, or no valid sample yet).
     */
    Error GetDeviation(uint8_t &aDeviation) const;

    /**
     * Notifies the estimator that the device mode changed.
     */
    void HandleDeviceModeChanged(void) { UpdateState(); }

private:
    static constexpr uint32_t kSampleInterval = OPENTHREAD_CONFIG_MAC_NOISE_FLOOR_ESTIMATOR_SAMPLE_INTERVAL;

    void UpdateState(void);
    void HandleNotifierEvents(Events aEvents);
    void HandleTimer(void);
    void ScheduleNextSample(void);

    using SampleTimer = TimerMilliIn<NoiseFloorEstimator, &NoiseFloorEstimator::HandleTimer>;

    bool               mEnabled;
    NoiseFloorAverager mAverager;
    SampleTimer        mTimer;
};

#endif // OPENTHREAD_CONFIG_MAC_NOISE_FLOOR_ESTIMATOR_ENABLE

} // namespace Mac
} // namespace ot

#endif // OT_CORE_MAC_NOISE_FLOOR_ESTIMATOR_HPP_
