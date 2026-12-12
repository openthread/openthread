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
        start = aNow;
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

void Initiator::Init(Instance &aInstance, const Config &aConfig)
{
    InstanceLocatorInit::Init(aInstance);

    mNext = nullptr;
    mKey  = AsCoreTypePtr(aConfig.mKey);
    mDoneCallback.Set(aConfig.mDoneCallback, aConfig.mDoneCallbackContext);
    mRequestCallback.Set(aConfig.mRequestCallback, aConfig.mRequestCallbackContext);
    mDstExtAddress  = AsCoreType(&aConfig.mDstExtAddress);
    mWakeInterval   = aConfig.GetWakeInterval();
    mWakeDuration   = aConfig.GetWakeDuration();
    mWakeChannel    = aConfig.GetWakeChannel();
    mLinkChannel    = aConfig.mLinkChannel;
    mRendezvousTime = aConfig.GetRendezvousTime();
    mRetryInterval  = aConfig.GetRetryInterval();
    mRetryCount     = aConfig.GetRetryCount();
    mIsUnicast      = aConfig.mIsUnicast;
    mIncludePanId   = aConfig.mIncludePanId;
    mHasConnParams  = aConfig.mHasConnParams;
}

void Initiator::Stop(void) { Get<InitiatorManager>().Stop(*this); }

Error Initiator::GetRequestInfo(RequestInfo &aRequestInfo) const
{
    OT_UNUSED_VARIABLE(aRequestInfo);

    return kErrorNotFound;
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

    now = Get<Radio::Radio>().GetNow();

    VerifyOrExit(aConfig.IsValid(now));
    VerifyOrExit(Get<KeyManager>().GetKeyList().Contains(AsCoreType(aConfig.mKey)));

    initiator = AllocateInitiator();
    VerifyOrExit(initiator != nullptr);

    initiator->Init(GetInstance(), aConfig);
    mInitiators.Push(*initiator);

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
    LinkedList<Initiator> removed;
    Initiator            *initiator;

    mInitiators.RemoveAllMatching(removed, aKey);

    while ((initiator = removed.Pop()) != nullptr)
    {
        initiator->mDoneCallback.InvokeIfSet(initiator, kErrorAbort);
        FreeInitiator(*initiator);
    }
}

} // namespace ThreadDirect
} // namespace ot

#endif // OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE
