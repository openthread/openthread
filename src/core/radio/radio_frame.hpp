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
 *   This file includes definitions for a radio frame.
 */

#ifndef OT_CORE_RADIO_RADIO_FRAME_HPP_
#define OT_CORE_RADIO_RADIO_FRAME_HPP_

#include "openthread-core-config.h"

#include <openthread/platform/radio.h>

#include "common/as_core_type.hpp"
#include "common/const_cast.hpp"
#include "common/error.hpp"
#include "common/numeric_limits.hpp"
#include "mac/mac_types.hpp"
#include "radio/radio_types.hpp"

namespace ot {
namespace Radio {

/**
 * @addtogroup core-radio
 *
 * @{
 */

class Frame;

/**
 * Represents a buffer for saving and restoring the PSDU and length of a radio frame.
 */
class SavedPsdu
{
public:
    /**
     * Initializes the `SavedPsdu` as empty (no saved PSDU).
     */
    SavedPsdu(void)
        : mLength(kInvalidLength)
    {
    }

    /**
     * Indicates whether a PSDU has been saved in this object.
     *
     * @retval TRUE   A PSDU has been saved.
     * @retval FALSE  No PSDU has been saved yet.
     */
    bool IsSaved(void) const { return (mLength != kInvalidLength); }

    /**
     * Saves the PSDU bytes and length from a given `Frame` into this object.
     *
     * @param[in] aFrame  The `Frame` to save the PSDU from.
     *
     * @retval kErrorNone    Successfully saved the PSDU from @p aFrame.
     * @retval kErrorNoBufs  The frame length exceeds the maximum size supported by `SavedPsdu`.
     */
    Error Save(const Frame &aFrame);

    /**
     * Restores the PSDU bytes and length of a given `Frame` from this object.
     *
     * If no PSDU has been saved (`IsSaved()` is `false`), this method does nothing.
     *
     * @param[in,out] aFrame  The `Frame` to restore the PSDU into.
     */
    void Restore(Frame &aFrame) const;

private:
    static constexpr uint16_t kMaxSize       = OT_RADIO_FRAME_MAX_SIZE;
    static constexpr uint16_t kInvalidLength = NumericLimits<uint16_t>::kMax;

    static_assert(kMaxSize < kInvalidLength, "kMaxSize must be less than kInvalidLength");

    uint16_t mLength;
    uint8_t  mPsdu[kMaxSize];
};

/**
 * Defines a CRTP base class providing property accessors for a radio frame.
 *
 * Users of this class should follow CRTP-style inheritance, where the `FrameType` class inherits from
 * `FrameProperties<FrameType>`.
 *
 * The `FrameType` class MUST provide a `GetFrame()` method returning a reference to the associated `Frame` with the
 * following signature:
 *
 *       const Frame &GetFrame(void) const;
 *
 * @tparam FrameType  The frame or frame-info type.
 */
template <typename FrameType> class FrameProperties
{
    friend FrameType;

public:
    /**
     * Indicates whether the frame is empty (no payload).
     *
     * @retval TRUE   The frame is empty (no PSDU payload).
     * @retval FALSE  The frame is not empty.
     */
    bool IsEmpty(void) const { return (AsFrame().mLength == 0); }

    /**
     * Returns the frame length (PSDU length).
     *
     * @returns The frame length.
     */
    uint16_t GetLength(void) const { return AsFrame().mLength; }

    /**
     * Sets the frame length.
     *
     * @param[in]  aLength  The frame length.
     */
    void SetLength(uint16_t aLength) { AsFrame().mLength = aLength; }

    /**
     * Returns the channel used for transmission or reception.
     *
     * @returns The channel used for transmission or reception.
     */
    uint8_t GetChannel(void) const { return AsFrame().mChannel; }

    /**
     * Returns a pointer to the PSDU.
     *
     * @returns A pointer to the PSDU.
     */
    uint8_t *GetPsdu(void) { return AsFrame().mPsdu; }

    /**
     * Returns a pointer to the PSDU.
     *
     * @returns A pointer to the PSDU.
     */
    const uint8_t *GetPsdu(void) const { return AsFrame().mPsdu; }

    /**
     * Returns a pointer to the PSDU starting at a given index.
     *
     * @param[in] aIndex   The index to start from.
     *
     * @returns A pointer to the PSDU starting at @p aIndex.
     */
    uint8_t *GetPsduStartingAt(uint16_t aIndex) { return GetPsdu() + aIndex; }

    /**
     * Returns a pointer to the PSDU starting at a given index.
     *
     * @param[in] aIndex   The index to start from.
     *
     * @returns A pointer to the PSDU starting at @p aIndex.
     */
    const uint8_t *GetPsduStartingAt(uint16_t aIndex) const { return GetPsdu() + aIndex; }

#if OPENTHREAD_CONFIG_MULTI_RADIO
    /**
     * Gets the radio link type of the frame.
     *
     * @returns Frame's radio link type.
     */
    Type GetRadioType(void) const { return static_cast<Type>(AsFrame().mRadioType); }

    /**
     * Sets the radio link type of the frame.
     *
     * @param[in] aRadioType  A radio link type.
     */
    void SetRadioType(Type aRadioType) { AsFrame().mRadioType = static_cast<uint8_t>(aRadioType); }
#endif

    /**
     * Saves the frame's PSDU bytes and length into a given `SavedPsdu`.
     *
     * @param[out] aSavedPsdu  The `SavedPsdu` to save the PSDU into.
     *
     * @retval kErrorNone    Successfully saved the PSDU into @p aSavedPsdu.
     * @retval kErrorNoBufs  The frame length exceeds the maximum size supported by `SavedPsdu`.
     */
    Error SavePsdu(SavedPsdu &aSavedPsdu) const { return aSavedPsdu.Save(AsFrame()); }

    /**
     * Restores the frame's PSDU bytes and length from a previously saved `SavedPsdu`.
     *
     * @param[in] aSavedPsdu  The `SavedPsdu` to restore the PSDU from.
     */
    void RestorePsdu(const SavedPsdu &aSavedPsdu) { aSavedPsdu.Restore(AsFrame()); }

private:
    FrameProperties(void) = default;

    const Frame &AsFrame(void) const { return static_cast<const FrameType *>(this)->GetFrame(); }
    Frame       &AsFrame(void) { return AsNonConst(AsConst(this)->AsFrame()); }
};

/**
 * Represents a radio frame.
 */
class Frame : public otRadioFrame, public FrameProperties<Frame>
{
    friend class FrameProperties<Frame>;

public:
    /**
     * Returns the maximum transmission unit size (MTU).
     *
     * @returns The maximum transmission unit (MTU).
     */
    uint16_t GetMtu(void) const
#if !OPENTHREAD_CONFIG_MULTI_RADIO && OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    {
        return k154MtuSize;
    }
#else
        ;
#endif

    /**
     * Returns the FCS size.
     *
     * @returns The FCS size.
     */
    uint8_t GetFcsSize(void) const
#if !OPENTHREAD_CONFIG_MULTI_RADIO && OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    {
        return k154FcsSize;
    }
#else
        ;
#endif

protected:
    static constexpr uint16_t k154MtuSize = OT_RADIO_FRAME_MAX_SIZE;
    static constexpr uint8_t  k154FcsSize = sizeof(uint16_t);

    const Frame &GetFrame(void) const { return *this; }
};

/**
 * Defines a CRTP base class providing property accessors for a received radio frame.
 *
 * Users of this class should follow CRTP-style inheritance, where the `RxType` class inherits from
 * `RxFrameProperties<RxType>`.
 *
 * The `RxType` class MUST provide a `GetFrame()` method returning a reference to the associated `Frame` with the
 * following signature:
 *
 *       const Frame &GetFrame(void) const;
 *
 * @tparam RxType  The frame or frame-info type.
 */
template <typename RxType> class RxFrameProperties
{
    friend RxType;

public:
    /**
     * Returns the RSSI in dBm used for reception.
     *
     * @returns The RSSI in dBm used for reception.
     */
    int8_t GetRssi(void) const { return AsFrame().mInfo.mRxInfo.mRssi; }

    /**
     * Sets the RSSI in dBm used for reception.
     *
     * @param[in]  aRssi  The RSSI in dBm used for reception.
     */
    void SetRssi(int8_t aRssi) { AsFrame().mInfo.mRxInfo.mRssi = aRssi; }

    /**
     * Returns the receive Link Quality Indicator.
     *
     * @returns The receive Link Quality Indicator.
     */
    uint8_t GetLqi(void) const { return AsFrame().mInfo.mRxInfo.mLqi; }

    /**
     * Sets the receive Link Quality Indicator.
     *
     * @param[in]  aLqi  The receive Link Quality Indicator.
     */
    void SetLqi(uint8_t aLqi) { AsFrame().mInfo.mRxInfo.mLqi = aLqi; }

    /**
     * Indicates whether or not the received frame is acknowledged with frame pending set.
     *
     * @retval TRUE   This frame is acknowledged with frame pending set.
     * @retval FALSE  This frame is acknowledged with frame pending not set.
     */
    bool IsAckedWithFramePending(void) const { return AsFrame().mInfo.mRxInfo.mAckedWithFramePending; }

    /**
     * Indicates whether or not the frame was acknowledged with a secured Enh-ACK.
     *
     * @retval TRUE   The frame was acknowledged with a secured Enh-ACK.
     * @retval FALSE  The frame was not acknowledged with a secured Enh-ACK.
     */
    bool IsAckedWithSecEnhAck(void) const { return AsFrame().mInfo.mRxInfo.mAckedWithSecEnhAck; }

    /**
     * Returns the frame counter from the received secured Enh-ACK.
     *
     * Only applicable when `IsAckedWithSecEnhAck()` is true.
     *
     * @returns The secured Enh-ACK frame counter.
     */
    uint32_t GetAckFrameCounter(void) const { return AsFrame().mInfo.mRxInfo.mAckFrameCounter; }

    /**
     * Returns the key index from the received secured Enh-ACK.
     *
     * Only applicable when `IsAckedWithSecEnhAck()` is true.
     *
     * @returns The secured Enh-ACK key index.
     */
    uint8_t GetAckKeyIndex(void) const { return AsFrame().mInfo.mRxInfo.mAckKeyId; }

    /**
     * Returns the timestamp when the frame was received.
     *
     * The value SHALL be the time of the local radio clock in
     * microseconds when the end of the SFD (or equivalently: the start
     * of the first symbol of the PHR) was present at the local antenna,
     * see the definition of a "symbol boundary" in IEEE 802.15.4-2020,
     * section 6.5.2 or equivalently the RMARKER definition in section
     * 6.9.1 (albeit both unrelated to OT).
     *
     * The time is relative to the local radio clock as defined by
     * `Radio::GetNow()`.
     *
     * @returns The timestamp in microseconds.
     */
    const Time64 &GetTimestamp(void) const { return AsFrame().mInfo.mRxInfo.mTimestamp; }

private:
    RxFrameProperties(void) = default;

    const Frame &AsFrame(void) const { return static_cast<const RxType *>(this)->GetFrame(); }
    Frame       &AsFrame(void) { return AsNonConst(AsConst(this)->AsFrame()); }
};

/**
 * Defines a CRTP base class providing property accessors for a transmitted radio frame.
 *
 * Users of this class should follow CRTP-style inheritance, where the `TxType` class inherits from
 * `TxFrameProperties<TxType>`.
 *
 * The `TxType` class MUST provide a `GetFrame()` method returning a reference to the associated `Frame` with the
 * following signature:
 *
 *       const Frame &GetFrame(void) const;
 *
 * @tparam TxType  The frame or frame-info type.
 */
template <typename TxType> class TxFrameProperties
{
    friend TxType;

public:
    /**
     * Sets the channel on which to send the frame.
     *
     * It also sets the `RxChannelAfterTxDone` to the same channel.
     *
     * @param[in]  aChannel  The channel used for transmission.
     */
    void SetChannel(uint8_t aChannel)
    {
        AsFrame().mChannel = aChannel;
        SetRxChannelAfterTxDone(aChannel);
    }

    /**
     * Sets TX power to send the frame.
     *
     * @param[in]  aTxPower  The tx power used for transmission.
     */
    void SetTxPower(int8_t aTxPower) { AsFrame().mInfo.mTxInfo.mTxPower = aTxPower; }

    /**
     * Gets the RX channel after frame TX is done.
     *
     * @returns The RX channel after frame TX is done.
     */
    uint8_t GetRxChannelAfterTxDone(void) const { return AsFrame().mInfo.mTxInfo.mRxChannelAfterTxDone; }

    /**
     * Sets the RX channel after frame TX is done.
     *
     * @param[in] aChannel   The RX channel after frame TX is done.
     */
    void SetRxChannelAfterTxDone(uint8_t aChannel) { AsFrame().mInfo.mTxInfo.mRxChannelAfterTxDone = aChannel; }

    /**
     * Returns the maximum number of backoffs the CSMA-CA algorithm will attempt before declaring a channel
     * access failure.
     *
     * Equivalent to macMaxCSMABackoffs in IEEE 802.15.4-2006.
     *
     * @returns The maximum number of backoffs the CSMA-CA algorithm will attempt before declaring a channel access
     *          failure.
     */
    uint8_t GetMaxCsmaBackoffs(void) const { return AsFrame().mInfo.mTxInfo.mMaxCsmaBackoffs; }

    /**
     * Sets the maximum number of backoffs the CSMA-CA algorithm will attempt before declaring a channel
     * access failure.
     *
     * Equivalent to macMaxCSMABackoffs in IEEE 802.15.4-2006.
     *
     * @param[in]  aMaxCsmaBackoffs  The maximum number of backoffs the CSMA-CA algorithm will attempt before declaring
     *                               a channel access failure.
     */
    void SetMaxCsmaBackoffs(uint8_t aMaxCsmaBackoffs) { AsFrame().mInfo.mTxInfo.mMaxCsmaBackoffs = aMaxCsmaBackoffs; }

    /**
     * Returns the maximum number of retries allowed after a transmission failure.
     *
     * Equivalent to macMaxFrameRetries in IEEE 802.15.4-2006.
     *
     * @returns The maximum number of retries allowed after a transmission failure.
     */
    uint8_t GetMaxFrameRetries(void) const { return AsFrame().mInfo.mTxInfo.mMaxFrameRetries; }

    /**
     * Sets the maximum number of retries allowed after a transmission failure.
     *
     * Equivalent to macMaxFrameRetries in IEEE 802.15.4-2006.
     *
     * @param[in]  aMaxFrameRetries  The maximum number of retries allowed after a transmission failure.
     */
    void SetMaxFrameRetries(uint8_t aMaxFrameRetries) { AsFrame().mInfo.mTxInfo.mMaxFrameRetries = aMaxFrameRetries; }

    /**
     * Indicates whether or not the frame is a retransmission.
     *
     * @retval TRUE   Frame is a retransmission
     * @retval FALSE  This is a new frame and not a retransmission of an earlier frame.
     */
    bool IsARetransmission(void) const { return AsFrame().mInfo.mTxInfo.mIsARetx; }

    /**
     * Sets the retransmission flag attribute.
     *
     * @param[in]  aIsARetx  TRUE if frame is a retransmission of an earlier frame, FALSE otherwise.
     */
    void SetIsARetransmission(bool aIsARetx) { AsFrame().mInfo.mTxInfo.mIsARetx = aIsARetx; }

    /**
     * Indicates whether or not CSMA-CA is enabled.
     *
     * @retval TRUE   CSMA-CA is enabled.
     * @retval FALSE  CSMA-CA is not enabled is not enabled.
     */
    bool IsCsmaCaEnabled(void) const { return AsFrame().mInfo.mTxInfo.mCsmaCaEnabled; }

    /**
     * Sets the CSMA-CA enabled attribute.
     *
     * @param[in]  aCsmaCaEnabled  TRUE if CSMA-CA must be enabled for this packet, FALSE otherwise.
     */
    void SetCsmaCaEnabled(bool aCsmaCaEnabled) { AsFrame().mInfo.mTxInfo.mCsmaCaEnabled = aCsmaCaEnabled; }

    /**
     * Returns the key used for frame encryption and authentication (AES CCM).
     *
     * @returns The key.
     */
    const Mac::KeyMaterial &GetAesKey(void) const { return AsCoreType(AsFrame().mInfo.mTxInfo.mAesKey); }

    /**
     * Sets the key used for frame encryption and authentication (AES CCM).
     *
     * @param[in]  aAesKey  The key.
     */
    void SetAesKey(const Mac::KeyMaterial &aAesKey) { AsFrame().mInfo.mTxInfo.mAesKey = &aAesKey; }

    /**
     * Clears the key pointer used for frame encryption and authentication (AES CCM).
     */
    void ClearAesKey(void) { AsFrame().mInfo.mTxInfo.mAesKey = nullptr; }

    /**
     * Returns the timestamp when the end of the SFD was present at the local antenna.
     *
     * @returns The timestamp in microseconds.
     */
    Time64 GetTimestamp(void) const { return AsFrame().mInfo.mTxInfo.mTimestamp; }

    /**
     * Sets the timestamp when the end of the SFD was present at the local antenna.
     *
     * @param[in] aTimestamp  The timestamp in microseconds.
     */
    void SetTimestamp(Time64 aTimestamp) { AsFrame().mInfo.mTxInfo.mTimestamp = aTimestamp; }

    /**
     * Indicates whether or not the frame has security processed.
     *
     * @retval TRUE   The frame already has security processed.
     * @retval FALSE  The frame does not have security processed.
     */
    bool IsSecurityProcessed(void) const { return AsFrame().mInfo.mTxInfo.mIsSecurityProcessed; }

    /**
     * Sets the security processed flag attribute.
     *
     * @param[in]  aIsSecurityProcessed  TRUE if the frame already has security processed.
     */
    void SetIsSecurityProcessed(bool aIsSecurityProcessed)
    {
        AsFrame().mInfo.mTxInfo.mIsSecurityProcessed = aIsSecurityProcessed;
    }

    /**
     * Indicates whether or not the frame contains the CSL IE.
     *
     * @retval TRUE   The frame contains the CSL IE.
     * @retval FALSE  The frame does not contain the CSL IE.
     */
    bool IsCslIePresent(void) const { return AsFrame().mInfo.mTxInfo.mCslPresent; }

    /**
     * Sets the CSL IE present flag.
     *
     * @param[in]  aCslPresent  TRUE if the frame contains the CSL IE.
     */
    void SetCslIePresent(bool aCslPresent) { AsFrame().mInfo.mTxInfo.mCslPresent = aCslPresent; }

    /**
     * Indicates whether or not the frame header is updated.
     *
     * @retval TRUE   The frame already has the header updated.
     * @retval FALSE  The frame does not have the header updated.
     */
    bool IsHeaderUpdated(void) const { return AsFrame().mInfo.mTxInfo.mIsHeaderUpdated; }

    /**
     * Sets the header updated flag attribute.
     *
     * @param[in]  aIsHeaderUpdated  TRUE if the frame header is updated.
     */
    void SetIsHeaderUpdated(bool aIsHeaderUpdated) { AsFrame().mInfo.mTxInfo.mIsHeaderUpdated = aIsHeaderUpdated; }

#if OPENTHREAD_CONFIG_TIME_SYNC_ENABLE
    /**
     * Sets the Time IE offset.
     *
     * @param[in]  aOffset  The Time IE offset, 0 means no Time IE.
     */
    void SetTimeIeOffset(uint8_t aOffset)
    {
        if (AsFrame().mInfo.mTxInfo.mIeInfo != nullptr)
        {
            AsFrame().mInfo.mTxInfo.mIeInfo->mTimeIeOffset = aOffset;
        }
    }

    /**
     * Gets the Time IE offset.
     *
     * @returns The Time IE offset, 0 means no Time IE.
     */
    uint8_t GetTimeIeOffset(void) const
    {
        return (AsFrame().mInfo.mTxInfo.mIeInfo != nullptr) ? AsFrame().mInfo.mTxInfo.mIeInfo->mTimeIeOffset : 0;
    }

    /**
     * Sets the offset to network time.
     *
     * @param[in]  aNetworkTimeOffset  The offset to network time.
     */
    void SetNetworkTimeOffset(int64_t aNetworkTimeOffset)
    {
        if (AsFrame().mInfo.mTxInfo.mIeInfo != nullptr)
        {
            AsFrame().mInfo.mTxInfo.mIeInfo->mNetworkTimeOffset = aNetworkTimeOffset;
        }
    }

    /**
     * Sets the time sync sequence.
     *
     * @param[in]  aTimeSyncSeq  The time sync sequence.
     */
    void SetTimeSyncSeq(uint8_t aTimeSyncSeq)
    {
        if (AsFrame().mInfo.mTxInfo.mIeInfo != nullptr)
        {
            AsFrame().mInfo.mTxInfo.mIeInfo->mTimeSyncSeq = aTimeSyncSeq;
        }
    }
#endif // OPENTHREAD_CONFIG_TIME_SYNC_ENABLE

    /**
     * Indicates whether or not a target transmission time is specified for the frame.
     *
     * @retval TRUE   If a target transmission time is specified.
     * @retval FALSE  If no target transmission time is specified.
     */
    bool IsTargetTxTimeSpecified(void) const { return GetTxDelay() != 0 || GetTxDelayBaseTime() != 0; }

    /**
     * Gets the target transmission time for the frame as a `Time32`.
     *
     * @returns The target transmission time.
     */
    Time32 GetTargetTxTime(void) const { return GetTxDelayBaseTime() + GetTxDelay(); }

    /**
     * Clears the target transmission time for the frame (sets delay and base time to zero).
     */
    void ClearTargetTxTime(void)
    {
        SetTxDelayBaseTime(0);
        SetTxDelay(0);
    }

    /**
     * Sets the target transmission time and base reference time for the frame.
     *
     * @param[in] aTargetTxTime  The target transmission time.
     * @param[in] aBaseTime      The base reference time.
     */
    void SetTargetTxTime(Time64 aTargetTxTime, Time64 aBaseTime)
    {
        SetTxDelayBaseTime(ConvertTime64To32(aBaseTime));
        SetTxDelay(static_cast<uint32_t>(aTargetTxTime - aBaseTime));
    }

private:
    TxFrameProperties(void) = default;

    uint32_t GetTxDelay(void) const { return AsFrame().mInfo.mTxInfo.mTxDelay; }
    void     SetTxDelay(uint32_t aTxDelay) { AsFrame().mInfo.mTxInfo.mTxDelay = aTxDelay; }
    Time32   GetTxDelayBaseTime(void) const { return AsFrame().mInfo.mTxInfo.mTxDelayBaseTime; }
    void SetTxDelayBaseTime(Time32 aTxDelayBaseTime) { AsFrame().mInfo.mTxInfo.mTxDelayBaseTime = aTxDelayBaseTime; }

    const Frame &AsFrame(void) const { return static_cast<const TxType *>(this)->GetFrame(); }
    Frame       &AsFrame(void) { return AsNonConst(AsConst(this)->AsFrame()); }
};

/**
 * @}
 */

} // namespace Radio
} // namespace ot

#endif // OT_CORE_RADIO_RADIO_FRAME_HPP_
