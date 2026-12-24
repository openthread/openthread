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
 *   This file includes definitions for the Nexus external node bridge interface.
 */

#ifndef OT_NEXUS_PLATFORM_NEXUS_EXTERNAL_NODE_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_EXTERNAL_NODE_HPP_

#include "openthread-core-config.h"

#include <deque>
#include <stdint.h>
#include <vector>

#include <openthread/platform/radio.h>

#include "nexus_radio.hpp"
#include "nexus_radio_model.hpp"
#include "nexus_scheduler.hpp"
#include "nexus_utils.hpp"
#include "common/error.hpp"

namespace ot {
namespace Nexus {

/**
 * Holds initial spatial, radio, power, and infrastructure-interface configuration for an external node.
 */
struct ExternalNodeConfig
{
    float   mX              = 0.0f;  ///< X coordinate.
    float   mY              = 0.0f;  ///< Y coordinate.
    float   mZ              = 0.0f;  ///< Z coordinate.
    float   mRadioRange     = 0.0f;  ///< Hard radio range limit (`<= 0.0f` for unbounded range).
    uint8_t mChannel        = 11;    ///< IEEE 802.15.4 channel number.
    int8_t  mTxPower        = 0;     ///< Transmit power in dBm.
    bool    mRxOn           = true;  ///< `true` if receiver is active when idle.
    bool    mPowered        = true;  ///< `true` if the external node is initially powered on.
    bool    mInfraIfEnabled = false; ///< `true` to participate in infrastructure-interface traffic.
};

/**
 * Represents an IEEE 802.15.4 radio frame delivered to an external node.
 */
struct ExternalRadioRxFrame
{
    uint8_t        mChannel     = 0;                     ///< IEEE 802.15.4 channel number.
    int8_t         mRssi        = OT_RADIO_RSSI_INVALID; ///< Received signal strength in dBm.
    uint8_t        mLqi         = 255;                   ///< Received Link Quality Indicator.
    uint64_t       mTimestampUs = 0;                     ///< Frame SFD reception timestamp in microseconds.
    const uint8_t *mPsdu        = nullptr;               ///< Pointer to PSDU bytes (valid during callback).
    uint16_t       mLength      = 0;                     ///< Length of PSDU in bytes.
};

/**
 * Represents an IEEE 802.15.4 Imm-ACK or Enh-ACK frame produced or received by an external node.
 */
struct ExternalRadioAck
{
    uint8_t  mPsdu[OT_RADIO_FRAME_MAX_SIZE] = {};                    ///< Raw IEEE 802.15.4 ACK PSDU bytes.
    uint16_t mLength                        = 0;                     ///< ACK PSDU length (`0` if no ACK).
    int8_t   mRssi                          = OT_RADIO_RSSI_INVALID; ///< Received ACK RSSI in dBm.
    uint8_t  mLqi                           = 255;                   ///< Received ACK LQI.
};

/**
 * Describes a radio frame transmission request submitted by an external node.
 */
struct ExternalRadioTxRequest
{
    const uint8_t *mPsdu          = nullptr; ///< Pointer to PSDU bytes to transmit.
    uint16_t       mLength        = 0;       ///< Length of PSDU in bytes (`1..OT_RADIO_FRAME_MAX_SIZE`).
    uint8_t        mChannel       = 11;      ///< IEEE 802.15.4 channel number.
    int8_t         mTxPower       = 0;       ///< Transmit power in dBm.
    bool           mAckRequested  = false;   ///< `true` if the transmitter expects an ACK frame.
    bool           mCsmaCaEnabled = false;   ///< `true` to perform CCA before transmitting in timed mode.
    int8_t         mCcaThreshold  = Radio::kDefaultCcaEnergyDetectThreshold; ///< CCA energy detect threshold in dBm.
};

/**
 * Holds callback hooks invoked by `Core` for an external node.
 */
struct ExternalNodeCallbacks
{
    /**
     * Callback invoked when an IEEE 802.15.4 radio frame is received by the external node.
     *
     * When the transmitted frame requests an acknowledgment, the callback may populate @p aOutAck (`mLength > 0`)
     * with an Imm-ACK or Enh-ACK PSDU to transmit back to the sender.
     *
     * @param[in]  aNodeId   The receiving external node ID.
     * @param[in]  aRxFrame  The received radio frame metadata and PSDU bytes.
     * @param[out] aOutAck   Optional ACK PSDU populated by the receiver (`mLength = 0` for no ACK).
     * @param[in]  aContext  Opaque user context registered with the external node.
     */
    using RadioRxCallback = void (*)(uint32_t                    aNodeId,
                                     const ExternalRadioRxFrame &aRxFrame,
                                     ExternalRadioAck           &aOutAck,
                                     void                       *aContext);

    /**
     * Callback invoked when a radio frame transmission submitted by the external node completes.
     *
     * @param[in] aNodeId   The transmitting external node ID.
     * @param[in] aAck      Pointer to the received ACK frame, or `nullptr` if none was received.
     * @param[in] aError    Transmission result (`kErrorNone`, `kErrorNoAck`, `kErrorChannelAccessFailure`, etc.).
     * @param[in] aContext  Opaque user context registered with the external node.
     */
    using RadioTxDoneCallback = void (*)(uint32_t aNodeId, const ExternalRadioAck *aAck, Error aError, void *aContext);

    /**
     * Callback invoked when an energy scan started for the external node completes.
     *
     * @param[in] aNodeId   The scanning external node ID.
     * @param[in] aMaxRssi  The peak observed channel RSSI in dBm.
     * @param[in] aContext  Opaque user context registered with the external node.
     */
    using EnergyScanDoneCallback = void (*)(uint32_t aNodeId, int8_t aMaxRssi, void *aContext);

    /**
     * Callback invoked when an infrastructure-interface IPv6 packet is delivered to the external node.
     *
     * @param[in] aNodeId   The receiving external node ID.
     * @param[in] aBytes    Pointer to the raw IPv6 packet bytes (valid during callback).
     * @param[in] aLength   Length of @p aBytes in bytes.
     * @param[in] aContext  Opaque user context registered with the external node.
     */
    using InfraIfRxCallback = void (*)(uint32_t aNodeId, const uint8_t *aBytes, uint16_t aLength, void *aContext);

    RadioRxCallback        mOnRadioRx        = nullptr; ///< Radio frame RX callback.
    RadioTxDoneCallback    mOnRadioTxDone    = nullptr; ///< Radio TX completion callback.
    EnergyScanDoneCallback mOnEnergyScanDone = nullptr; ///< Energy scan completion callback.
    InfraIfRxCallback      mOnInfraIfRx      = nullptr; ///< Infrastructure-interface IPv6 RX callback.
    void                  *mContext          = nullptr; ///< Opaque user context passed to all callbacks.
};

/**
 * Stores per-node state for an external node registered with `Core`.
 */
struct ExternalNode
{
    enum TxPhase : uint8_t
    {
        kTxIdle,
        kTxPendingInstant,
        kTxInstantActive,
        kTxPendingTimed,
        kTxCca,
        kTxAir,
        kTxAckWaitTimeout,
        kTxAckTurnaround,
        kTxAckAir,
    };

    struct TxState
    {
        TxState(void);
        void Reset(void);
        bool IsActive(void) const { return mPhase != kTxIdle; }

        TxPhase            mPhase               = kTxIdle;
        uint8_t            mChannel             = 0;
        int8_t             mTxPower             = 0;
        int8_t             mCcaThreshold        = Radio::kDefaultCcaEnergyDetectThreshold;
        bool               mCsmaCaEnabled       = false;
        bool               mAckRequested        = false;
        bool               mAckIsExternal       = false;
        bool               mAckFramePending     = false;
        int8_t             mAckRxRssi           = OT_RADIO_RSSI_INVALID;
        uint32_t           mAckNodeId           = kInvalidNodeId;
        uint64_t           mToken               = 0;
        uint64_t           mTxSfdTimeUs         = 0;
        uint64_t           mTxEndTimeUs         = 0;
        uint64_t           mAckSfdTimeUs        = 0;
        uint64_t           mAckNodeResetCount   = 0;
        uint64_t           mAckNodeDisableCount = 0;
        uint64_t           mAckExtInstanceToken = 0;
        uint64_t           mAckExtPowerOffCount = 0;
        Scheduler::EventId mEventId             = Scheduler::kInvalidEventId;
        Radio::Frame       mTxFrame;
        Radio::Frame       mAckFrame;
    };

    ExternalNode(uint32_t                     aId,
                 uint64_t                     aInstanceToken,
                 const ExternalNodeConfig    &aConfig,
                 const ExternalNodeCallbacks &aCallbacks);

    void          SetPosition(float aX, float aY, float aZ);
    void          SetRadioRange(float aRadioRange);
    RadioEndpoint ToRadioEndpoint(void) const;
    bool          CanReceiveOnChannel(uint8_t aChannel) const;
    bool          CanReceiveTimedOnChannel(uint8_t aChannel) const;
    bool          IsTxActive(void) const { return mTx.IsActive(); }
    bool          IsAckPending(void) const { return mPendingAckCount > 0; }
    bool          IsAckOnAir(void) const { return mAckOnAirCount > 0; }
    bool          IsAckTxBusy(void) const { return IsAckPending() || IsAckOnAir(); }

    uint32_t                         mId                      = kInvalidNodeId;
    uint64_t                         mInstanceToken           = 0;
    uint64_t                         mPowerOffCount           = 0;
    uint64_t                         mInfraIfDisableCount     = 0;
    float                            mX                       = 0.0f;
    float                            mY                       = 0.0f;
    float                            mZ                       = 0.0f;
    float                            mRadioRange              = 0.0f;
    uint8_t                          mChannel                 = 11;
    int8_t                           mTxPower                 = 0;
    bool                             mRxOn                    = true;
    bool                             mPowered                 = true;
    bool                             mInfraIfEnabled          = false;
    bool                             mEnergyScanning          = false;
    bool                             mHasPendingInfraIfAction = false;
    uint8_t                          mEnergyScanChannel       = 0;
    uint16_t                         mPendingAckCount         = 0;
    uint16_t                         mAckOnAirCount           = 0;
    Scheduler::EventId               mEnergyScanEventId       = Scheduler::kInvalidEventId;
    ExternalNodeCallbacks            mCallbacks;
    TxState                          mTx;
    std::deque<std::vector<uint8_t>> mPendingInfraIfTx;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_EXTERNAL_NODE_HPP_
