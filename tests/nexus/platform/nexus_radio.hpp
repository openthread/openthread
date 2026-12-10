/*
 *  Copyright (c) 2024, The OpenThread Authors.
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

#ifndef OT_NEXUS_PLATFORM_NEXUS_RADIO_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_RADIO_HPP_

#include "mac_frame.h"
#include "nexus_scheduler.hpp"
#include "instance/instance.hpp"

namespace ot {
namespace Nexus {

struct Radio
{
    static constexpr uint16_t kMaxFrameSize = OT_RADIO_FRAME_MAX_SIZE;

    static constexpr uint16_t kMaxSrcMatchShort = 80;
    static constexpr uint16_t kMaxSrcMatchExt   = 10;

    static constexpr int8_t kRadioSensitivity                = -100;
    static constexpr int8_t kDefaultTxPower                  = 0;
    static constexpr int8_t kDefaultCcaEnergyDetectThreshold = -75;

    static constexpr otRadioCaps kDefaultCaps =
        (OT_RADIO_CAPS_TRANSMIT_SEC | OT_RADIO_CAPS_ALT_SHORT_ADDR | OT_RADIO_CAPS_SCHEDULED_TX |
         OT_RADIO_CAPS_ENERGY_SCAN | OT_RADIO_CAPS_IDLE_RSSI);

    static constexpr uint8_t kEnhAckProbingDataMaxLen = 2;
    static constexpr uint8_t kLinkMetricsMax          = 255;
    static constexpr uint8_t kLinkMetricsScale        = 130;
    static constexpr int16_t kRssiOffset              = 130;

    static constexpr uint64_t kPhyHeaderLenBytes = 6;
    static constexpr uint64_t kUsPerByte250Kbps  = 32;
    static constexpr uint64_t kCcaDurationUs     = 128;
    static constexpr uint64_t kAckTurnaroundUs   = 192;
    static constexpr uint64_t kAckWaitTimeoutUs  = 1000;

    using State = otRadioState;

    static constexpr State kStateDisabled = OT_RADIO_STATE_DISABLED;
    static constexpr State kStateSleep    = OT_RADIO_STATE_SLEEP;
    static constexpr State kStateReceive  = OT_RADIO_STATE_RECEIVE;
    static constexpr State kStateTransmit = OT_RADIO_STATE_TRANSMIT;

    enum TxType : uint8_t
    {
        kRegularTx,
        kScheduledTx,
    };

    enum TimedTxPhase : uint8_t
    {
        kTimedTxIdle,
        kTimedTxCca,
        kTimedTxAir,
        kTimedTxAckWaitTimeout,
        kTimedTxAckTurnaround,
        kTimedTxAckAir,
    };

    struct Frame : public Mac::TxFrame
    {
        Frame(void);
        explicit Frame(const Frame &aFrame);

        void Reset(void);

        /**
         * Updates the frame with the proper IEEE 802.15.4 FCS.
         */
        void UpdateFcs(void);

        uint8_t mPsduBuffer[kMaxFrameSize];
    };

    struct TimedTx
    {
        TimedTx(void);
        void Reset(void);
        bool IsActive(void) const { return mPhase != kTimedTxIdle; }

        TimedTxPhase       mPhase;
        TxType             mTxType;
        uint8_t            mChannel;
        bool               mAckFramePending : 1;
        int8_t             mAckRxRssi;
        uint32_t           mTxNodeId;
        uint32_t           mAckNodeId;
        uint64_t           mTxEndTimeUs;
        uint64_t           mAckSfdTimeUs;
        Scheduler::EventId mEventId;
        Frame              mAckFrame;
    };

    struct LinkMetricsInfo
    {
        bool Matches(Mac::ShortAddress aShortAddress) const { return mShortAddress == aShortAddress; }
        bool Matches(const Mac::ExtAddress &aExtAddress) const { return mExtAddress == aExtAddress; }

        Mac::ShortAddress mShortAddress;
        Mac::ExtAddress   mExtAddress;
        otLinkMetrics     mMetrics;
    };

    static uint64_t CalcFrameDurationUs(uint16_t aPsduLength)
    {
        return (kPhyHeaderLenBytes + aPsduLength) * kUsPerByte250Kbps;
    }

    Radio(void);
    void Reset(void);
    void CancelScheduledTx(void);
    void CancelEnergyScan(void);
    void CancelTimedTx(void);
    void CancelPendingAcks(void);
    bool IsTimedTxActive(void) const { return mTimedTx.IsActive(); }
    bool IsAckTxBusy(void) const { return (mPendingAckCount > 0) || (mAckOnAirCount > 0); }
    bool CanReceiveOnChannel(uint8_t aChannel) const;
    bool CanReceiveTimedOnChannel(uint8_t aChannel) const;
    bool Matches(const Mac::Address &aAddress, Mac::PanId aPanId) const;
    bool HasFramePendingFor(const Mac::Address &aAddress) const;

    /**
     * Sets the noise this node's receiver sees on every channel.
     *
     * The noise is added to the radio model's ambient noise floor for this node only. It is reported by
     * `otPlatRadioGetRssi()`, `otPlatRadioGetIdleRssi()` and energy scans, and in interference mode it also raises
     * this node's receive threshold. By default no noise is set, and the radio model alone applies.
     *
     * @param[in] aRssi  The noise in dBm, or `OT_RADIO_RSSI_INVALID` to clear it.
     */
    void SetNoiseRssi(int8_t aRssi);

    /**
     * Sets the noise this node's receiver sees on a given channel.
     *
     * @param[in] aChannel  The channel.
     * @param[in] aRssi     The noise in dBm, or `OT_RADIO_RSSI_INVALID` to clear it.
     */
    void SetNoiseRssi(uint8_t aChannel, int8_t aRssi);

    /**
     * Gets the noise set for this node's receiver on a given channel.
     *
     * @param[in] aChannel  The channel.
     *
     * @returns The noise in dBm, or `OT_RADIO_RSSI_INVALID` if none is set.
     */
    int8_t GetNoiseRssi(uint8_t aChannel) const;

    Error   ConfigureEnhAckProbing(Mac::ShortAddress      aShortAddress,
                                   const Mac::ExtAddress *aExtAddress,
                                   otLinkMetrics          aMetrics);
    uint8_t GenerateEnhAckProbingData(const Mac::Address &aAddress, uint8_t aLqi, int8_t aRssi, uint8_t *aData) const;

    otRadioCaps                             mCaps; // Kept across `Reset()`, like the hardware.
    State                                   mState;
    bool                                    mPromiscuous : 1;
    bool                                    mSrcMatchEnabled : 1;
    bool                                    mMacFrameCounterReset : 1;
    bool                                    mScheduledTxPending : 1;
    bool                                    mEnergyScanning : 1;
    uint8_t                                 mChannel;
    uint8_t                                 mEnergyScanChannel;
    int8_t                                  mTxPower;
    int8_t                                  mCcaEnergyDetectThreshold;
    int8_t                                  mNoiseRssi[ot::Radio::kChannelMax - ot::Radio::kChannelMin + 1];
    Mac::PanId                              mPanId;
    uint32_t                                mEnergyScanNodeId;
    uint32_t                                mAckSelfNodeId;
    uint16_t                                mPendingAckCount;
    uint16_t                                mAckOnAirCount;
    uint64_t                                mDisableCount;
    uint64_t                                mScheduledTxTime;
    Scheduler::EventId                      mScheduledTxEventId;
    Scheduler::EventId                      mEnergyScanEventId;
    Frame                                   mTxFrame;
    Frame                                   mScheduledTxFrame;
    TimedTx                                 mTimedTx;
    otRadioIeInfo                           mTxIeInfo;
    otRadioIeInfo                           mScheduledTxIeInfo;
    otRadioContext                          mRadioContext;
    Array<uint16_t, kMaxSrcMatchShort>      mSrcMatchShortEntries;
    Array<Mac::ExtAddress, kMaxSrcMatchExt> mSrcMatchExtEntries;

    Array<LinkMetricsInfo, OPENTHREAD_CONFIG_MLE_LINK_METRICS_MAX_SERIES_SUPPORTED> mLinkMetricsEntries;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_RADIO_HPP_
