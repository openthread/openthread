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
 *   This file implements data poll (mac data request command) sender class.
 */

#include "data_poll_sender.hpp"

#include "instance/instance.hpp"

namespace ot {

RegisterLogModule("DataPollSender");

DataPollSender::DataPollSender(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mEnabled(false)
    , mAttachMode(false)
    , mRetxMode(false)
    , mPollTimeoutCounter(0)
    , mPollTxFailureCounter(0)
    , mRemainingFastPolls(0)
    , mFastPollRequesters(0)
    , mPollPeriod(0)
    , mExternalPollPeriod(0)
    , mTimerStartTime(0)
    , mTimer(aInstance)
{
}

const Neighbor &DataPollSender::GetParent(void) const
{
    const Neighbor &parentCandidate = Get<Mle::Mle>().GetParentCandidate();

    return parentCandidate.IsStateValid() ? parentCandidate : Get<Mle::Mle>().GetParent();
}

void DataPollSender::StartPolling(void)
{
    VerifyOrExit(!mEnabled);

    mEnabled = true;
    ScheduleNextPoll(kRecalculatePollPeriod);

exit:
    return;
}

void DataPollSender::StopPolling(void)
{
    mTimer.Stop();
    ClearFastPollRequesters();
    mAttachMode           = false;
    mRetxMode             = false;
    mPollTimeoutCounter   = 0;
    mPollTxFailureCounter = 0;
    mRemainingFastPolls   = 0;
    mEnabled              = false;
}

Error DataPollSender::SendDataPoll(void)
{
    Error error;

    VerifyOrExit(mEnabled, error = kErrorInvalidState);
    VerifyOrExit(!Get<Mac::Mac>().GetRxOnWhenIdle(), error = kErrorInvalidState);

    VerifyOrExit(GetParent().IsStateValidOrRestoring(), error = kErrorInvalidState);

    mTimer.Stop();

    SuccessOrExit(error = Get<Mac::Mac>().RequestDataPollTransmission());

exit:

    switch (error)
    {
    case kErrorNone:
        LogDebg("Sending data poll");
        ScheduleNextPoll(kUsePreviousPollPeriod);
        break;

    case kErrorInvalidState:
        LogWarn("Data poll tx requested while data polling was not enabled!");
        StopPolling();
        break;

    default:
        LogWarnOnError(error, "request data poll tx");
        ScheduleNextPoll(kRecalculatePollPeriod);
        break;
    }

    return error;
}

void DataPollSender::HandlePollTimer(void)
{
#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE && (OPENTHREAD_CONFIG_MAC_DATA_POLL_SKIP_CSL_THRESHOLD > 0)
    if (!TrySkipFastPoll())
#endif
    {
        IgnoreError(SendDataPoll());
    }
}

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE && (OPENTHREAD_CONFIG_MAC_DATA_POLL_SKIP_CSL_THRESHOLD > 0)
bool DataPollSender::TrySkipFastPoll(void)
{
    bool      shouldSkip = false;
    TimeMilli now;
    TimeMilli keepAliveDeadline;
    TimeMilli nextFireTime;

    VerifyOrExit(!mAttachMode && !mRetxMode && (mRemainingFastPolls > 0));
    VerifyOrExit(Get<Mac::Mac>().IsCslSampleSoon(OPENTHREAD_CONFIG_MAC_DATA_POLL_SKIP_CSL_THRESHOLD));

    now               = TimerMilli::GetNow();
    keepAliveDeadline = mTimerStartTime + GetKeepAlivePollPeriod();

    VerifyOrExit(now < keepAliveDeadline);

    LogDebg("Skipping data poll: CSL sample scheduled within %u ms",
            OPENTHREAD_CONFIG_MAC_DATA_POLL_SKIP_CSL_THRESHOLD);

    mRemainingFastPolls--;

    if (mRemainingFastPolls == 0)
    {
        ClearFastPollRequesters();
    }

    mPollPeriod  = CalculatePollPeriod();
    nextFireTime = (mRemainingFastPolls > 0) ? Min(now + mPollPeriod, keepAliveDeadline) : keepAliveDeadline;
    mTimer.FireAt(nextFireTime);

    shouldSkip = true;

exit:
    return shouldSkip;
}
#endif

#if OPENTHREAD_CONFIG_MULTI_RADIO
Error DataPollSender::GetPollDestinationAddress(Mac::Address &aDest, Radio::Type &aRadioType) const
#else
Error DataPollSender::GetPollDestinationAddress(Mac::Address &aDest) const
#endif
{
    Error           error  = kErrorNone;
    const Neighbor &parent = GetParent();

    VerifyOrExit(parent.IsStateValidOrRestoring(), error = kErrorAbort);

    // Use extended address attaching to a new parent (i.e. parent is the parent candidate).
    if ((Get<Mac::Mac>().GetShortAddress() == Mac::kShortAddrInvalid) ||
        (&parent == &Get<Mle::Mle>().GetParentCandidate()))
    {
        aDest.SetExtended(parent.GetExtAddress());
    }
    else
    {
        aDest.SetShort(parent.GetRloc16());
    }

#if OPENTHREAD_CONFIG_MULTI_RADIO
    aRadioType = Get<RadioSelector>().SelectPollFrameRadio(parent);
#endif

exit:
    return error;
}

Error DataPollSender::SetExternalPollPeriod(uint32_t aPeriod)
{
    Error error = kErrorNone;

    if (aPeriod != 0)
    {
        VerifyOrExit(aPeriod >= kMinPollPeriod, error = kErrorInvalidArgs);
    }

    VerifyOrExit(mExternalPollPeriod != aPeriod);

    mExternalPollPeriod = aPeriod;
    ScheduleNextPoll(kRecalculatePollPeriod);

exit:
    return error;
}

void DataPollSender::HandlePollTxDone(Mac::TxFrame::ParseInfo &aFrameInfo, Error aError)
{
    bool    shouldRecalculatePollPeriod = false;
    uint8_t maxRetxAttempts;

    VerifyOrExit(mEnabled);

    if (!aFrameInfo.IsEmpty())
    {
        Get<MeshForwarder>().UpdateNeighborOnFrameTxDone(aFrameInfo, aError, aFrameInfo.mAddrs.mDestination,
                                                         /* aIsDataPoll */ true);
    }

    if (GetParent().IsStateInvalid())
    {
        StopPolling();
        IgnoreError(Get<Mle::Mle>().BecomeDetached());
        ExitNow();
    }

    switch (aError)
    {
    case kErrorNone:

        if (mRemainingFastPolls != 0)
        {
            mRemainingFastPolls--;

            if (mRemainingFastPolls == 0)
            {
                shouldRecalculatePollPeriod = true;
                ClearFastPollRequesters();
            }
        }

        if (mRetxMode)
        {
            mRetxMode                   = false;
            mPollTxFailureCounter       = 0;
            shouldRecalculatePollPeriod = true;
        }

        break;

    case kErrorChannelAccessFailure:
    case kErrorAbort:
        mRetxMode                   = true;
        shouldRecalculatePollPeriod = true;
        break;

    default:
        mPollTxFailureCounter++;

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
        maxRetxAttempts = aFrameInfo.Has<Mac::CslIe>() ? kMaxCslPollRetxAttempts : kMaxPollRetxAttempts;
#else
        maxRetxAttempts = kMaxPollRetxAttempts;
#endif

        LogInfoOnError(aError, "send data poll, retx:%u/%u", mPollTxFailureCounter, maxRetxAttempts);

        if (mPollTxFailureCounter < maxRetxAttempts)
        {
            if (!mRetxMode)
            {
                mRetxMode                   = true;
                shouldRecalculatePollPeriod = true;
            }
        }
        else
        {
            mRetxMode                   = false;
            mPollTxFailureCounter       = 0;
            shouldRecalculatePollPeriod = true;
        }

        break;
    }

    if (shouldRecalculatePollPeriod)
    {
        ScheduleNextPoll(kRecalculatePollPeriod);
    }

exit:
    return;
}

void DataPollSender::HandlePollTimeout(void)
{
    // A data poll timeout happened, i.e., the ack in response to
    // a data poll indicated that a frame was pending, but no frame
    // was received after timeout interval.

    VerifyOrExit(mEnabled);

    mPollTimeoutCounter++;

    LogInfo("Data poll timeout, retry:%d/%d", mPollTimeoutCounter, kQuickPollsAfterTimeout);

    if (mPollTimeoutCounter < kQuickPollsAfterTimeout)
    {
        IgnoreError(SendDataPoll());
    }
    else
    {
        mPollTimeoutCounter = 0;
    }

exit:
    return;
}

void DataPollSender::ProcessRxFrame(const Mac::RxFrame::ParseInfo &aFrameInfo)
{
    VerifyOrExit(mEnabled);

    mPollTimeoutCounter = 0;

    if (aFrameInfo.mIsFramePending)
    {
        IgnoreError(SendDataPoll());
    }

exit:
    return;
}

#if OPENTHREAD_CONFIG_THREAD_VERSION >= OT_THREAD_VERSION_1_2
void DataPollSender::ProcessTxDone(const Mac::TxFrame::ParseInfo &aFrameInfo,
                                   const Mac::RxFrame::ParseInfo &aAckFrameInfo,
                                   Error                          aError)
{
    bool sendDataPoll = false;

    VerifyOrExit(mEnabled);
    VerifyOrExit(Get<Mle::Mle>().GetParent().IsEnhancedKeepAliveSupported());
    VerifyOrExit(aFrameInfo.mIsSecurityEnabled);

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
    if (aFrameInfo.IsARetransmission() && aFrameInfo.Has<Mac::CslIe>())
    {
        // For retransmission frame, use a data poll to resync its parent with correct CSL phase
        sendDataPoll = true;
    }
#endif

    if (aError == kErrorNone && aAckFrameInfo.GetRxFrame() != nullptr)
    {
        mPollTimeoutCounter = 0;

        if (aAckFrameInfo.mIsFramePending)
        {
            sendDataPoll = true;
        }
        else
        {
            ResetKeepAliveTimer();
        }
    }

    if (sendDataPoll)
    {
        IgnoreError(SendDataPoll());
    }

exit:
    return;
}
#endif // OPENTHREAD_CONFIG_THREAD_VERSION >= OT_THREAD_VERSION_1_2

void DataPollSender::SetAttachMode(bool aMode)
{
    VerifyOrExit(mAttachMode != aMode);

    mAttachMode = aMode;
    ScheduleNextPoll(kRecalculatePollPeriod);

exit:
    return;
}

void DataPollSender::RequestFastPolls(Requester aRequester, uint8_t aNumFastPolls)
{
    bool shouldSched;

    VerifyOrExit(aNumFastPolls > 0);

    AddFastPollRequester(aRequester);

    shouldSched         = (mRemainingFastPolls == 0);
    mRemainingFastPolls = Max(mRemainingFastPolls, aNumFastPolls);

    if (shouldSched)
    {
        ScheduleNextPoll(kRecalculatePollPeriod);
    }

exit:
    return;
}

void DataPollSender::CancelFastPolls(Requester aRequester)
{
    RemoveFastPollRequester(aRequester);

    if (!HasAnyFastPollRequester())
    {
        VerifyOrExit(mRemainingFastPolls > 0);
        mRemainingFastPolls = 0;
        ScheduleNextPoll(kRecalculatePollPeriod);
    }

exit:
    return;
}

void DataPollSender::ResetKeepAliveTimer(void)
{
    if (mTimer.IsRunning() && mPollPeriod == DetermineMaxPollPeriod())
    {
        mTimerStartTime = TimerMilli::GetNow();
        mTimer.StartAt(mTimerStartTime, mPollPeriod);
    }
}

void DataPollSender::ScheduleNextPoll(PollPeriodSelector aPollPeriodSelector)
{
    TimeMilli now;
    uint32_t  oldPeriod;

    VerifyOrExit(mEnabled);

    oldPeriod = mPollPeriod;

    if (aPollPeriodSelector == kRecalculatePollPeriod)
    {
        mPollPeriod = CalculatePollPeriod();
    }

    now = TimerMilli::GetNow();

    if (!mTimer.IsRunning())
    {
        mTimerStartTime = now;
        mTimer.StartAt(mTimerStartTime, mPollPeriod);
        ExitNow();
    }

    VerifyOrExit(oldPeriod != mPollPeriod);

    // If poll interval did change and re-starting the timer from
    // last start time with new poll interval would fire quickly
    // (i.e., fires within window `[now, now + kMinPollPeriod]`)
    // add an extra minimum delay of `kMinPollPeriod`. This
    // ensures that when an internal or external request triggers
    // a switch to a shorter poll interval, the first data poll
    // will not be sent too quickly (and possibly before the
    // response is available/prepared on the parent node).

    if (mTimerStartTime + mPollPeriod < now + kMinPollPeriod)
    {
        mTimer.StartAt(now, kMinPollPeriod);
    }
    else
    {
        mTimer.StartAt(mTimerStartTime, mPollPeriod);
    }

exit:
    return;
}

uint32_t DataPollSender::GetKeepAlivePollPeriod(void) const
{
    uint32_t period = DetermineMaxPollPeriod();

    if (mExternalPollPeriod != 0)
    {
        period = Min(period, mExternalPollPeriod);
    }

    period = Max(period, kMinPollPeriod);

    return period;
}

uint32_t DataPollSender::CalculatePollPeriod(void) const
{
    uint32_t period = GetKeepAlivePollPeriod();

    if (mAttachMode)
    {
        period = Min(period, kAttachDataPollPeriod);
    }

    if (mRetxMode)
    {
        period = Min(period, kRetxPollPeriod);

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
        if (Get<Mle::Mle>().IsCslEnabled())
        {
            period = Min(period, Get<Mle::Mle>().GetCslPeriodInMsec());
        }
#endif
    }

    if (mRemainingFastPolls != 0)
    {
        period = Min(period, kFastPollPeriod);
    }

    period = Max(period, kMinPollPeriod);

    return period;
}

uint32_t DataPollSender::DetermineMaxPollPeriod(void) const
{
    // Derives the maximum poll period from the child (and CSL) timeout interval,
    // ensuring the child sends a data poll before its timeout expires.

    static constexpr uint32_t kPollAhead    = kRetxPollPeriod * kMaxPollRetxAttempts;
    static constexpr uint32_t kTimeoutLimit = Time::MsecToSec(TimerMilli::kMaxDelay);

    uint32_t timeout   = Get<Mle::Mle>().GetTimeout();
    uint32_t pollAhead = kPollAhead;
    uint32_t period;

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE && OPENTHREAD_CONFIG_MAC_CSL_AUTO_SYNC_ENABLE
    if (Get<Mle::Mle>().IsCslEnabled())
    {
        timeout   = Min(timeout, Get<Mle::Mle>().GetCslTimeout());
        pollAhead = kRetxPollPeriod;
    }
#endif

    timeout = Min(timeout, kTimeoutLimit);
    period  = Time::SecToMsec(timeout);

    if (period > pollAhead)
    {
        period -= pollAhead;
    }

    period = Max(period, kMinPollPeriod);

    return period;
}

Mac::TxFrame *DataPollSender::PrepareDataRequest(Mac::TxFrames &aTxFrames)
{
    Mac::TxFrame           *frame = nullptr;
    Mac::TxFrame::BuildInfo buildInfo;

#if OPENTHREAD_CONFIG_MULTI_RADIO
    Radio::Type radio;

    SuccessOrExit(GetPollDestinationAddress(buildInfo.mAddrs.mDestination, radio));
    frame = &aTxFrames.GetTxFrame(radio);
#else
    SuccessOrExit(GetPollDestinationAddress(buildInfo.mAddrs.mDestination));
    frame = &aTxFrames.GetTxFrame();
#endif

    if (buildInfo.mAddrs.mDestination.IsExtended())
    {
        buildInfo.mAddrs.mSource.SetExtended(Get<Mac::Mac>().GetExtAddress());
    }
    else
    {
        buildInfo.mAddrs.mSource.SetShort(Get<Mac::Mac>().GetShortAddress());
    }

    buildInfo.mPanIds.SetBothSourceDestination(Get<Mac::Mac>().GetPanId());

    buildInfo.mType          = Mac::Frame::kTypeMacCmd;
    buildInfo.mCommandId     = Mac::Frame::kCmdDataRequest;
    buildInfo.mSecurityLevel = Mac::Frame::kSecurityEncMic32;
    buildInfo.mKeyIdMode     = Mac::Frame::kKeyIdMode1;

    Get<MessageFramer>().PrepareMacHeaders(*frame, buildInfo);

#if OPENTHREAD_CONFIG_MAC_HEADER_IE_SUPPORT && OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
    if (buildInfo.mAppendCslIe)
    {
        // Disable frame retransmission when the data poll has CSL IE included
        aTxFrames.SetMaxFrameRetries(0);
    }
#endif

exit:
    return frame;
}

} // namespace ot
