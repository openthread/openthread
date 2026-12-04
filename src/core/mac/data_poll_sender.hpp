/*
 *  Copyright (c) 2017, The OpenThread Authors.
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
 *   This file includes definitions for data poll (mac data request command) sender.
 */

#ifndef OT_CORE_MAC_DATA_POLL_SENDER_HPP_
#define OT_CORE_MAC_DATA_POLL_SENDER_HPP_

#include "openthread-core-config.h"

#include "common/code_utils.hpp"
#include "common/locator.hpp"
#include "common/non_copyable.hpp"
#include "common/timer.hpp"
#include "mac/mac.hpp"
#include "mac/mac_frame.hpp"
#include "thread/neighbor.hpp"

namespace ot {

/**
 * @addtogroup core-data-poll-sender
 *
 * @brief
 *   This module includes definitions for data poll sender.
 *
 * @{
 */

/**
 * Implements the data poll (mac data request command) sender.
 */

class DataPollSender : public InstanceLocator, private NonCopyable
{
public:
    static constexpr uint8_t kDefaultFastPolls = 8; ///< Default number of fast poll tx (See `RequestFastPolls()`).

    /**
     * Represents a requester of fast data polls.
     */
    enum Requester : uint8_t
    {
        kRequesterMle        = (1 << 0), ///< MLE
        kRequesterSrpClient  = (1 << 1), ///< SRP Client
        kRequesterMlrManager = (1 << 2), ///< MLR Manager
        kRequesterUser       = (1 << 3), ///< User or test
    };

    /**
     * Initializes the data poll sender object.
     *
     * @param[in]  aInstance   A reference to the OpenThread instance.
     */
    explicit DataPollSender(Instance &aInstance);

    /**
     * Instructs the data poll sender to start sending periodic data polls.
     *
     * If already started and polling, calling this method has no effect.
     */
    void StartPolling(void);

    /**
     * Instructs the data poll sender to stop sending periodic data polls.
     *
     * Also resets transient polling state (such as attach mode and fast-poll counters), and can be called safely even
     * if polling is already stopped.
     */
    void StopPolling(void);

    /**
     * Enqueues a data poll (an IEEE 802.15.4 Data Request) message.
     *
     * @retval kErrorNone          Successfully enqueued a data poll message
     * @retval kErrorAlready       A data poll message is already enqueued.
     * @retval kErrorInvalidState  Device is not in rx-off-when-idle mode.
     * @retval kErrorNoBufs        Insufficient message buffers available.
     */
    Error SendDataPoll(void);

    /**
     * Sets/clears a user-specified/external data poll period.
     *
     * Value of zero for `aPeriod` clears the user-specified poll period.
     *
     * If the user provides a non-zero poll period, the user value specifies the maximum period between data
     * request transmissions. Note that OpenThread may send data request transmissions more frequently when expecting
     * a control-message from a parent or in case of data poll transmission failures or timeouts, or when the specified
     * value is larger than the child timeout.
     *
     * A non-zero `aPeriod` should be larger than or equal to `OPENTHREAD_CONFIG_MAC_MINIMUM_POLL_PERIOD` (10ms) or
     * this method returns `kErrorInvalidArgs`.
     *
     * @param[in]  aPeriod  The data poll period in milliseconds.
     *
     * @retval kErrorNone           Successfully set/cleared user-specified poll period.
     * @retval kErrorInvalidArgs    If aPeriod is invalid.
     */
    Error SetExternalPollPeriod(uint32_t aPeriod);

    /**
     * Gets the current user-specified/external data poll period.
     *
     * @returns  The data poll period in milliseconds.
     */
    uint32_t GetExternalPollPeriod(void) const { return mExternalPollPeriod; }

    /**
     * Informs the data poll sender that a data poll frame transmission has completed.
     *
     * In case of transmit failure, the data poll sender may choose to send the next data poll more quickly (up to
     * some fixed number of attempts).
     *
     * @param[in] aFrameInfo  The data poll frame information.
     * @param[in] aError      Error status of a data poll frame transmission.
     */
    void HandlePollTxDone(Mac::TxFrame::ParseInfo &aFrameInfo, Error aError);

    /**
     * Informs the data poll sender that a data poll timeout happened, i.e., when the ack in response to
     * a data request command indicated that a frame was pending, but no frame was received after timeout interval.
     *
     * Data poll sender may choose to transmit another data poll immediately (up to some fixed number of attempts).
     */
    void HandlePollTimeout(void);

    /**
     * Informs the data poll sender to process a received MAC frame.
     *
     * @param[in] aFrameInfo     The received frame parsed information to process.
     */
    void ProcessRxFrame(const Mac::RxFrame::ParseInfo &aFrameInfo);

#if OPENTHREAD_CONFIG_THREAD_VERSION >= OT_THREAD_VERSION_1_2
    /**
     * Informs the data poll sender to process a transmitted MAC frame.
     *
     * @param[in]  aFrameInfo     The sent frame information.
     * @param[in]  aAckFrameInfo  The ACK frame information (its `mFrame` may be `nullptr` if no ACK was received).
     * @param[in]  aError         kErrorNone when the frame was transmitted successfully,
     *                            kErrorNoAck when the frame was transmitted but no ACK was received,
     *                            kErrorChannelAccessFailure when the tx failed due to activity on the channel,
     *                            kErrorAbort when transmission was aborted for other reasons.
     */
    void ProcessTxDone(const Mac::TxFrame::ParseInfo &aFrameInfo,
                       const Mac::RxFrame::ParseInfo &aAckFrameInfo,
                       Error                          aError);
#endif

    /**
     * Asks the data poll sender to recalculate the poll period.
     *
     * This is mainly used to inform the poll sender that a parameter impacting the poll period (e.g., the child's
     * timeout value which is used to determine the default data poll period) is modified.
     */
    void RecalculatePollPeriod(void) { ScheduleNextPoll(kRecalculatePollPeriod); }

    /**
     * Sets/clears the attach mode on data poll sender.
     *
     * When attach mode is enabled, the data poll sender will send data polls at a faster rate determined by
     * poll period configuration option `OPENTHREAD_CONFIG_MAC_ATTACH_DATA_POLL_PERIOD`.
     *
     * @param[in]  aMode  The mode value.
     */
    void SetAttachMode(bool aMode);

    /**
     * Requests the data poll sender to send the next given number of polls at a faster rate (`kFastPollPeriod`).
     *
     * This is used by OpenThread components when expecting a response from the parent. If @p aNumFastPolls is zero,
     * calling this method has no effect.
     *
     * Active requesters are tracked as a bitmask. If multiple requesters request fast polls (or the same requester
     * calls this method again, such as on a retransmission), @p aRequester is marked active and the remaining fast
     * poll count is updated to the maximum of the current remaining count and @p aNumFastPolls.
     *
     * Fast polling continues until either the remaining fast poll count reaches zero (which also clears all active
     * requesters) or all active requesters cancel their requests via `CancelFastPolls()`. Because requesters are
     * tracked by bitmask, a single `CancelFastPolls()` call clears @p aRequester even if `RequestFastPolls()` was
     * called multiple times by that requester.
     *
     * @param[in] aRequester     The requester asking for fast polls.
     * @param[in] aNumFastPolls  Number of fast polls to send.
     */
    void RequestFastPolls(Requester aRequester, uint8_t aNumFastPolls);

    /**
     * Cancels a prior fast poll request from a given requester (for example, once the expected response is received).
     *
     * Clears @p aRequester from the set of active fast poll requesters. If no other requesters remain active, fast
     * polling stops immediately and the normal poll period is recalculated. If other requesters are still active, fast
     * polling continues until their requests are also cancelled or the remaining fast poll count reaches zero. Calling
     * this method when @p aRequester has no active request has no effect.
     *
     * @param[in] aRequester  The requester cancelling its fast poll request.
     */
    void CancelFastPolls(Requester aRequester);

    /**
     * Gets the maximum data polling period in use.
     *
     * The maximum data poll period is determined based as the minimum of the user-specified poll interval and the
     * default poll interval.
     *
     * @returns The maximum data polling period in use.
     */
    uint32_t GetKeepAlivePollPeriod(void) const;

    /**
     * Resets the timer for sending keep-alive messages.
     */
    void ResetKeepAliveTimer(void);

    /**
     * Prepares and returns a data request command frame.
     *
     * @param[in] aTxFrames  The set of TxFrames for all radio links.
     *
     * @returns The data poll frame.
     */
    Mac::TxFrame *PrepareDataRequest(Mac::TxFrames &aTxFrames);

private:
    static constexpr uint8_t kQuickPollsAfterTimeout = 5; // Quick data poll tx in case of back-to-back poll timeouts.
    static constexpr uint8_t kMaxPollRetxAttempts    = OPENTHREAD_CONFIG_FAILED_CHILD_TRANSMISSIONS;
    static constexpr uint8_t kMaxCslPollRetxAttempts = OPENTHREAD_CONFIG_MAC_DEFAULT_MAX_FRAME_RETRIES_DIRECT;

    // Poll period under different conditions (in milliseconds).
    static constexpr uint32_t kAttachDataPollPeriod = OPENTHREAD_CONFIG_MAC_ATTACH_DATA_POLL_PERIOD;
    static constexpr uint32_t kRetxPollPeriod       = OPENTHREAD_CONFIG_MAC_RETX_POLL_PERIOD;
    static constexpr uint32_t kFastPollPeriod       = 188;
    static constexpr uint32_t kMinPollPeriod        = OPENTHREAD_CONFIG_MAC_MINIMUM_POLL_PERIOD;

    enum PollPeriodSelector : uint8_t
    {
        kUsePreviousPollPeriod,
        kRecalculatePollPeriod,
    };

    void            ClearFastPollRequesters(void) { mFastPollRequesters = 0; }
    void            AddFastPollRequester(Requester aRequester) { mFastPollRequesters |= aRequester; }
    void            RemoveFastPollRequester(Requester aRequester) { mFastPollRequesters &= ~aRequester; }
    bool            HasAnyFastPollRequester(void) const { return (mFastPollRequesters != 0); }
    uint32_t        DetermineMaxPollPeriod(void) const;
    void            ScheduleNextPoll(PollPeriodSelector aPollPeriodSelector);
    uint32_t        CalculatePollPeriod(void) const;
    const Neighbor &GetParent(void) const;
    void            HandlePollTimer(void);
#if OPENTHREAD_CONFIG_MULTI_RADIO
    Error GetPollDestinationAddress(Mac::Address &aDest, Radio::Type &aRadioType) const;
#else
    Error GetPollDestinationAddress(Mac::Address &aDest) const;
#endif
#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE && (OPENTHREAD_CONFIG_MAC_DATA_POLL_SKIP_CSL_THRESHOLD > 0)
    bool TrySkipFastPoll(void);
#endif

    using PollTimer = TimerMilliIn<DataPollSender, &DataPollSender::HandlePollTimer>;

    bool      mEnabled : 1;
    bool      mAttachMode : 1;
    bool      mRetxMode : 1;
    uint8_t   mPollTimeoutCounter;
    uint8_t   mPollTxFailureCounter;
    uint8_t   mRemainingFastPolls;
    uint8_t   mFastPollRequesters;
    uint32_t  mPollPeriod;
    uint32_t  mExternalPollPeriod;
    TimeMilli mTimerStartTime;
    PollTimer mTimer;
};

/**
 * @}
 */

} // namespace ot

#endif // OT_CORE_MAC_DATA_POLL_SENDER_HPP_
