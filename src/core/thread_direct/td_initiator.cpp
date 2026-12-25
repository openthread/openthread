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
 *   This file includes implementation of Thread Direct Wake Initiator.
 */

#include "td_initiator.hpp"

#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE

#include "instance/instance.hpp"
#include "thread_direct/td_commands.hpp"

namespace ot {
namespace ThreadDirect {

RegisterLogModule("TdInitiator");

//---------------------------------------------------------------------------------------------------------------------
// Initiator::Config

bool Initiator::Config::IsValid(Radio::Time64 aNow) const
{
    static_assert(kMaxFutureStartOffset + kMaxInterval <= TimerMicro::kMaxDelay,
                  "kMaxFutureStartOffset + kMaxInterval exceeds TimerMicro::kMaxDelay");

    bool valid = false;

    VerifyOrExit(mKey != nullptr);
    VerifyOrExit(Radio::IsChannelValid(GetWakeChannel()));
    VerifyOrExit((mLinkChannel == 0) || Radio::IsChannelValid(mLinkChannel));
    VerifyOrExit(GetWakeInterval() <= kMaxInterval);

    if (mHasConnParams)
    {
        VerifyOrExit((mRetryInterval == 0) ||
                     IsValueInRange<uint8_t>(mRetryInterval, kMinRetryInterval, kMaxRetryInterval));
        VerifyOrExit(mRetryCount <= kMaxRetryCount);
    }

    if (mStartTime > aNow)
    {
        VerifyOrExit(mStartTime - aNow <= kMaxFutureStartOffset);
    }

    valid = true;

exit:
    return valid;
}

Radio::Time64 Initiator::Config::DetermineStartTime(Radio::Time64 aNow) const
{
    Radio::Time64 start;

    if (mStartTime == 0)
    {
        start = aNow + kDefaultStartDelay;
    }
    else if (mStartTime >= aNow)
    {
        start = mStartTime;
    }
    else
    {
        uint64_t interval  = GetWakeInterval();
        uint64_t remainder = (aNow - mStartTime) % interval;

        start = (remainder == 0) ? aNow : (aNow + (interval - remainder));
    }

    return start;
}

//---------------------------------------------------------------------------------------------------------------------
// Initiator

void Initiator::Init(Instance &aInstance, const Config &aConfig, Radio::Time64 aNow)
{
    InstanceLocatorInit::Init(aInstance);

    mNext = nullptr;
    mKey  = AsCoreTypePtr(aConfig.mKey);
    mDoneCallback.Set(aConfig.mDoneCallback, aConfig.mDoneCallbackContext);
    mRequestCallback.Set(aConfig.mRequestCallback, aConfig.mRequestCallbackContext);
    mDstExtAddress  = AsCoreType(&aConfig.mDstExtAddress);
    mWakeInterval   = aConfig.GetWakeInterval();
    mWakeDuration   = aConfig.GetWakeDuration();
    mWakeStartTime  = aConfig.DetermineStartTime(aNow);
    mNextWakeTxTime = mWakeStartTime;
    mWakeChannel    = aConfig.GetWakeChannel();
    mLinkChannel    = aConfig.mLinkChannel;
    mRendezvousTime = aConfig.GetRendezvousTime();
    mRetryInterval  = aConfig.GetRetryInterval();
    mRetryCount     = aConfig.GetRetryCount();
    mIsUnicast      = aConfig.mIsUnicast;
    mIncludePanId   = aConfig.mIncludePanId;
    mHasConnParams  = aConfig.mHasConnParams;
    mExpireTime     = DetermineExpireTime(aNow);
    SetToUintMax(mFirstWakeFrameCounter);
    mRxRequest.Clear();
}

void Initiator::Stop(void) { Get<InitiatorManager>().Stop(*this); }

Error Initiator::GetRequestInfo(RequestInfo &aRequestInfo) const
{
    Error error = kErrorNotFound;

    VerifyOrExit(mRxRequest.mIsValid);

    aRequestInfo.mRxTimestamp = mRxRequest.mRxTimestamp;
    aRequestInfo.mExtAddress  = mRxRequest.mExtAddress;
    error                     = kErrorNone;

exit:
    return error;
}

uint32_t Initiator::DetermineRendezvousTimeInUsec(void) const
{
    return static_cast<uint32_t>(mRendezvousTime) * kRendezvousTimeUnit;
}

uint32_t Initiator::DetermineRetryIntervalInUsec(void) const
{
    return static_cast<uint32_t>(mRetryInterval) * kRetryIntervalUnit;
}

uint8_t Initiator::DetermineLinkChannel(void) const { return (mLinkChannel != 0) ? mLinkChannel : mWakeChannel; }

uint32_t Initiator::DetermineMaxWakeCount(void) const { return (mWakeDuration - 1) / mWakeInterval + 1; }

TimeMilli Initiator::DetermineExpireTime(Radio::Time64 aNow) const
{
    // Determines the `TimeMilli` when this initiator finishes and can be
    // freed. This is calculated as the end of the final Connection Window
    // (after the last possible Wake frame and all of its retry windows) plus
    // `kCompletionGracePeriod` (to allow any Link Request received near the
    // end of the last window to finish reception and be processed).

    static constexpr uint64_t kMaxTotalDurationUs =
        Config::kMaxFutureStartOffset + NumericLimits<uint32_t>::kMax +
        static_cast<uint64_t>(NumericLimits<uint8_t>::kMax) * kRendezvousTimeUnit +
        static_cast<uint64_t>(Config::kMaxRetryCount) * Config::kMaxRetryInterval * kRetryIntervalUnit +
        kConnWindowDuration + kCompletionGracePeriod;

    static_assert(DivideAndRoundUp<uint64_t>(kMaxTotalDurationUs, Time::kOneMsecInUsec) <= TimerMilli::kMaxDelay,
                  "Maximum initiator lifetime exceeds TimerMilli::kMaxDelay");

    Radio::Time64 expireTime = mWakeStartTime;

    expireTime += static_cast<uint64_t>(DetermineMaxWakeCount() - 1) * mWakeInterval;
    expireTime += DetermineRendezvousTimeInUsec();
    expireTime += mRetryCount * DetermineRetryIntervalInUsec();
    expireTime += kConnWindowDuration + kCompletionGracePeriod;

    return TimerMilli::GetNow() +
           static_cast<uint32_t>(DivideAndRoundUp<uint64_t>(expireTime - aNow, Time::kOneMsecInUsec));
}

Error Initiator::DetermineConnWindow(ConnWindowSearchMode aMode, Radio::Time64 aTime, TimedRx &aTimedRx) const
{
    Error    error         = kErrorNotFound;
    uint32_t wakeCount     = DetermineMaxWakeCount();
    uint32_t retryInterval = DetermineRetryIntervalInUsec();
    TimedRx  firstWindow;

    aTimedRx.Clear();

    firstWindow.Init(mWakeStartTime + DetermineRendezvousTimeInUsec(), kConnWindowDuration, DetermineLinkChannel());

    // Each Wake frame (`0` to `wakeCount - 1`) schedules `mRetryCount + 1`
    // Connection Windows spaced by `retryInterval`. For each retry count `k`,
    // locate the matching Wake frame's window according to `aMode` and keep
    // the earliest (`kNextConnWindowAtOrAfter`) or latest
    // (`kPrevConnWindowAtOrBefore`) across all `k`.

    for (uint8_t k = 0; k <= mRetryCount; k++, firstWindow.AdvanceStartTime(retryInterval))
    {
        TimedRx  candidate = firstWindow;
        uint64_t index;

        switch (aMode)
        {
        case kNextConnWindowAtOrAfter:
            if (candidate.HasEnded(aTime))
            {
                index = 1 + (aTime - candidate.GetEndTime()) / mWakeInterval;

                if (index >= wakeCount)
                {
                    continue;
                }

                candidate.AdvanceStartTime(static_cast<uint32_t>(index * mWakeInterval));
            }

            if (!aTimedRx.IsSpecified() || (candidate.GetStartTime() < aTimedRx.GetStartTime()))
            {
                aTimedRx = candidate;
            }
            break;

        case kPrevConnWindowAtOrBefore:
            if (!candidate.HasStarted(aTime))
            {
                continue;
            }

            index = Min<uint64_t>((aTime - candidate.GetStartTime()) / mWakeInterval, wakeCount - 1);
            candidate.AdvanceStartTime(static_cast<uint32_t>(index * mWakeInterval));

            if (!aTimedRx.IsSpecified() || (candidate.GetStartTime() > aTimedRx.GetStartTime()))
            {
                aTimedRx = candidate;
            }
            break;
        }
    }

    VerifyOrExit(aTimedRx.IsSpecified());
    error = kErrorNone;

exit:
    return error;
}

void Initiator::DetermineNextTx(SchedInfo &aSchedInfo)
{
    TxRequest request;

    if (aSchedInfo.KeepScheduledRequestBy(this, SchedInfo::kTdInitiatorPriority))
    {
        ExitNow();
    }

    VerifyOrExit(mKey->GetFrameCounter() != NumericLimits<uint32_t>::kMax);

    if (mNextWakeTxTime <= aSchedInfo.GetNow())
    {
        uint64_t remainder = (aSchedInfo.GetNow() - mNextWakeTxTime) % mWakeInterval;

        mNextWakeTxTime = aSchedInfo.GetNow() + (mWakeInterval - remainder);
    }

    VerifyOrExit(mNextWakeTxTime - mWakeStartTime < mWakeDuration);

    request.mTxTime          = mNextWakeTxTime;
    request.mPrepareCallback = &Initiator::PrepareWakeFrame;
    request.mTxDoneCallback  = &Initiator::HandleWakeTxDone;
    request.mContext         = this;

    aSchedInfo.Update(request, SchedInfo::kTdInitiatorPriority);

exit:
    return;
}

Error Initiator::PrepareWakeFrame(Radio::Time64 aTxTime, Mac::TxFrame &aFrame, void *aContext)
{
    return static_cast<Initiator *>(aContext)->PrepareWakeFrame(aTxTime, aFrame);
}

void Initiator::HandleWakeTxDone(Mac::TxFrame &aTxFrame, Mac::RxFrame *aAckFrame, Error aError, void *aContext)
{
    static_cast<Initiator *>(aContext)->HandleWakeTxDone(aTxFrame, aAckFrame, aError);
}

Error Initiator::PrepareWakeFrame(Radio::Time64 aTxTime, Mac::TxFrame &aFrame)
{
    Error                        error = kErrorNone;
    uint32_t                     frameCounter;
    Mac::TxFrame::BuildInfo      buildInfo;
    Mac::TxFrame::PayloadBuilder payloadBuilder;
    WakeCommand::Info            cmdInfo;
    Mac::TxFrame::ParseInfo      frameInfo;

    OT_UNUSED_VARIABLE(aTxTime);

    frameCounter = mKey->GetFrameCounter();
    VerifyOrExit(frameCounter != NumericLimits<uint32_t>::kMax, error = kErrorFailed);

    buildInfo.mType             = Mac::Frame::kTypeMacCmd;
    buildInfo.mVersion          = Mac::Frame::kVersion2015;
    buildInfo.mSecurityLevel    = Mac::Frame::kSecurityEncMic32;
    buildInfo.mKeyIdMode        = Mac::Frame::kKeyIdMode2;
    buildInfo.mSuppressSequence = true;
    buildInfo.mAddrs.mSource.SetExtended(Get<Mac::SubMac>().GetExtAddress());

    if (mIsUnicast)
    {
        buildInfo.mAddrs.mDestination.SetExtended(mDstExtAddress);
    }
    else if (mIncludePanId)
    {
        buildInfo.mAddrs.mDestination.SetShort(Mac::kShortAddrBroadcast);
    }

    if (mIncludePanId)
    {
        buildInfo.mPanIds.SetBothSourceDestination(Get<Mac::SubMac>().GetPanId());
    }

    aFrame.PrepareHeaders(buildInfo, payloadBuilder);
    aFrame.SetAckRequest(false);

    cmdInfo.Clear();

    if (mRendezvousTime != WakeCommand::kDefaultRendezvousTime)
    {
        cmdInfo.mHasRendezvousTime = true;
        cmdInfo.mRendezvousTime    = mRendezvousTime;
    }

    if (mHasConnParams)
    {
        cmdInfo.mHasConnParams = true;
        cmdInfo.mRetryInterval = mRetryInterval;
        cmdInfo.mRetryCount    = mRetryCount;
    }

    if (mLinkChannel != 0)
    {
        cmdInfo.mHasChannel = true;
        cmdInfo.mChannel    = mLinkChannel;
    }

    SuccessOrExit(error = cmdInfo.PrepareIn(payloadBuilder));
    aFrame.FinishPayload(payloadBuilder);

    aFrame.SetChannel(mWakeChannel);
    aFrame.SetCsmaCaEnabled(false);

    SuccessOrExit(error = frameInfo.ParseFrom(aFrame, Mac::Frame::kParseFully));

    mKey->GetId().WriteTo(frameInfo);
    frameInfo.WriteFrameCounter(frameCounter);
    mKey->IncrementFrameCounter();

    mFirstWakeFrameCounter = Min(mFirstWakeFrameCounter, frameCounter);

    frameInfo.SetAesKey(mKey->GetKeyMaterial());
    frameInfo.ProcessTransmitAesCcm(Get<Mac::SubMac>().GetExtAddress());
    frameInfo.ClearAesKey();

exit:
    return error;
}

void Initiator::HandleWakeTxDone(Mac::TxFrame &aTxFrame, Mac::RxFrame *aAckFrame, Error aError)
{
    OT_UNUSED_VARIABLE(aTxFrame);
    OT_UNUSED_VARIABLE(aAckFrame);
    OT_UNUSED_VARIABLE(aError);

    mNextWakeTxTime += mWakeInterval;
}

bool Initiator::ProcessRxFrame(Mac::RxFrame::ParseInfo &aFrameInfo, const KeyId &aKeyId)
{
    bool                     processed = false;
    Radio::SavedPsdu         savedPsdu;
    TimedRx                  connWindow;
    LinkRequestCommand::Info cmdInfo;
    Peer                    *peer;

    VerifyOrExit(mKey->HasId(aKeyId));
    VerifyOrExit(mFirstWakeFrameCounter != NumericLimits<uint32_t>::kMax);
    VerifyOrExit(aFrameInfo.GetChannel() == DetermineLinkChannel());

    if (mIsUnicast)
    {
        VerifyOrExit(aFrameInfo.mAddrs.mSource.GetExtended() == mDstExtAddress);
    }

    if (mIncludePanId)
    {
        VerifyOrExit(aFrameInfo.mPanIds.IsDestinationPresent());
    }

    SuccessOrExit(DetermineConnWindow(kPrevConnWindowAtOrBefore,
                                      aFrameInfo.GetTimestamp() + Mac::SubMac::kTimedRxTimeAhead, connWindow));

    SuccessOrExit(aFrameInfo.SavePsdu(savedPsdu));
    SuccessOrExit(aFrameInfo.ProcessReceiveAesCcm(aFrameInfo.mAddrs.mSource.GetExtended(), mKey->GetKeyMaterial()));

    SuccessOrExit(cmdInfo.ParseFrom(aFrameInfo.mPayload, aFrameInfo.GetTimestamp()));
    VerifyOrExit(cmdInfo.IsValid());

    VerifyOrExit(cmdInfo.mEchoedFrameCounter >= mFirstWakeFrameCounter);
    VerifyOrExit(cmdInfo.mEchoedFrameCounter < mKey->GetFrameCounter());

    // Frame authenticated with `mKey` and matched this initiator. Mark as
    // processed so it is not passed to other initiators or normal MAC.

    processed = true;

    peer = mKey->GetPeers().Find(aFrameInfo.mAddrs.mSource.GetExtended());

    if (peer != nullptr)
    {
        SuccessOrExit(peer->VerifyAndUpdateFrameCounter(aFrameInfo.mFrameCounter));
    }
    else
    {
        peer = mKey->GetPeers().AddNew(aFrameInfo.mAddrs.mSource.GetExtended(), aFrameInfo.mFrameCounter);
        VerifyOrExit(peer != nullptr);
    }

    // Save preliminary request details. Additional fields (such as
    // `connWindow`, `cmdInfo`, and `mFrameCounter`) will be stored here in a
    // future change when link establishment is implemented.

    mRxRequest.mIsValid     = true;
    mRxRequest.mRxTimestamp = aFrameInfo.GetTimestamp();
    mRxRequest.mExtAddress  = aFrameInfo.mAddrs.mSource.GetExtended();

    mRequestCallback.InvokeIfSet(this);

exit:
    if (!processed && savedPsdu.IsSaved())
    {
        aFrameInfo.RestorePsdu(savedPsdu);
    }

    return processed;
}

//---------------------------------------------------------------------------------------------------------------------
// InitiatorManager::Iterator

void InitiatorManager::Iterator::Init(Instance &aInstance)
{
    mPtr = aInstance.Get<InitiatorManager>().GetInitiatorList().GetHead();
}

Initiator *InitiatorManager::Iterator::GetNext(void)
{
    Initiator *initiator = static_cast<Initiator *>(mPtr);

    if (initiator != nullptr)
    {
        mPtr = initiator->GetNext();
    }

    return initiator;
}

//---------------------------------------------------------------------------------------------------------------------
// InitiatorManager

InitiatorManager::InitiatorManager(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mTimer(aInstance)
{
}

#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_USE_HEAP_ENABLE
InitiatorManager::~InitiatorManager(void)
{
    Initiator *initiator;

    while ((initiator = mInitiators.Pop()) != nullptr)
    {
        initiator->Free();
    }
}
#endif

Initiator *InitiatorManager::AllocateInitiator(void)
{
    Initiator *initiator;

#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_USE_HEAP_ENABLE
    if ((kMaxInitiators != 0) && (mInitiators.CountAllEntries() >= kMaxInitiators))
    {
        initiator = nullptr;
    }
    else
    {
        initiator = Initiator::Allocate();
    }
#else
    initiator = mPool.Allocate();
#endif

    return initiator;
}

void InitiatorManager::FreeInitiator(Initiator &aInitiator)
{
    Get<Mac::SubMac>().mTxScheduler.CancelRequestBy(&aInitiator);
    Get<Mac::SubMac>().mListenScheduler.UpdateOnTdInitiatorChange();
    UpdateTimer();

#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_USE_HEAP_ENABLE
    aInitiator.Free();
#else
    mPool.Free(aInitiator);
#endif
}

Initiator *InitiatorManager::Start(const Initiator::Config &aConfig)
{
    Initiator    *initiator = nullptr;
    Radio::Time64 now;

    VerifyOrExit(Get<Mac::SubMac>().RadioSupports(Radio::kCapScheduledTx));

    now = Get<Radio::Radio>().GetNow();

    VerifyOrExit(aConfig.IsValid(now));
    VerifyOrExit(Get<KeyManager>().GetKeyList().Contains(AsCoreType(aConfig.mKey)));

    initiator = AllocateInitiator();
    VerifyOrExit(initiator != nullptr);

    initiator->Init(GetInstance(), aConfig, now);
    mInitiators.Push(*initiator);
    Get<Mac::SubMac>().mTxScheduler.Update();
    Get<Mac::SubMac>().mListenScheduler.UpdateOnTdInitiatorChange();
    mTimer.FireAtIfEarlier(initiator->mExpireTime);

exit:
    return initiator;
}

void InitiatorManager::Stop(Initiator &aInitiator)
{
    SuccessOrExit(mInitiators.Remove(aInitiator));
    FreeInitiator(aInitiator);

exit:
    return;
}

void InitiatorManager::HandleKeyUnregistered(Key &aKey)
{
    Initiator *initiator;

    while ((initiator = mInitiators.RemoveMatching(aKey)) != nullptr)
    {
        initiator->mDoneCallback.InvokeIfSet(initiator, kErrorAbort);
        FreeInitiator(*initiator);
    }
}

void InitiatorManager::DetermineNextTx(TxSchedInfo &aSchedInfo)
{
    for (Initiator &initiator : mInitiators)
    {
        initiator.DetermineNextTx(aSchedInfo);
    }
}

void InitiatorManager::DetermineNextConnWindow(ListenSchedInfo &aSchedInfo, uint8_t aPriority)
{
    Radio::Time64 now = aSchedInfo.GetNow().GetAsTime64();

    for (const Initiator &initiator : mInitiators)
    {
        Initiator::TimedRx timedRx;

        if (initiator.DetermineConnWindow(Initiator::kNextConnWindowAtOrAfter, now, timedRx) == kErrorNone)
        {
            timedRx.ApplyTimeAhead();
            aSchedInfo.Update(timedRx, aPriority);
        }
    }
}

bool InitiatorManager::ProcessRxFrame(Mac::RxFrame::ParseInfo &aFrameInfo)
{
    bool  processed = false;
    KeyId keyId;

    VerifyOrExit(!mInitiators.IsEmpty());

    VerifyOrExit(aFrameInfo.mParsedFully);

    VerifyOrExit(aFrameInfo.mType == Mac::Frame::kTypeMacCmd);
    VerifyOrExit(aFrameInfo.mVersion == Mac::Frame::kVersion2015);
    VerifyOrExit(aFrameInfo.mIsAckRequest);
    VerifyOrExit(aFrameInfo.mIsSecurityEnabled);

    VerifyOrExit(!aFrameInfo.mPanIds.IsSourcePresent());

    if (aFrameInfo.mPanIds.IsDestinationPresent())
    {
        VerifyOrExit(Mac::MatchPanIds(aFrameInfo.mPanIds.GetDestination(), Get<Mac::SubMac>().GetPanId()));
    }

    VerifyOrExit(aFrameInfo.mAddrs.mSource.IsExtended());
    VerifyOrExit(aFrameInfo.mAddrs.mSource.GetExtended() != Get<Mac::SubMac>().GetExtAddress());

    VerifyOrExit(aFrameInfo.mAddrs.mDestination.IsExtended());
    VerifyOrExit(aFrameInfo.mAddrs.mDestination.GetExtended() == Get<Mac::SubMac>().GetExtAddress());

    VerifyOrExit(aFrameInfo.mSecurityLevel == Mac::Frame::kSecurityEncMic32);
    SuccessOrExit(keyId.ReadFrom(aFrameInfo));
    VerifyOrExit(aFrameInfo.mFrameCounter != NumericLimits<uint32_t>::kMax);

    for (Initiator &initiator : mInitiators)
    {
        if (initiator.ProcessRxFrame(aFrameInfo, keyId))
        {
            processed = true;
            break;
        }
    }

exit:
    return processed;
}

void InitiatorManager::UpdateTimer(void)
{
    NextFireTime nextTime;

    for (const Initiator &initiator : mInitiators)
    {
        nextTime.UpdateIfEarlier(initiator.mExpireTime);
    }

    mTimer.FireAt(nextTime);
}

void InitiatorManager::HandleTimer(void)
{
    ExpirationChecker checker(TimerMilli::GetNow());
    Initiator        *initiator;

    while ((initiator = mInitiators.RemoveMatching(checker)) != nullptr)
    {
        initiator->mDoneCallback.InvokeIfSet(initiator, kErrorNone);
        FreeInitiator(*initiator);
    }

    UpdateTimer();
}

} // namespace ThreadDirect
} // namespace ot

#endif // OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE
