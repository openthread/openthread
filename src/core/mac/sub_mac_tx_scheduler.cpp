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
 *   This file implements the `SubMac` TX scheduler.
 */

#include "sub_mac.hpp"

#if OT_CONFIG_MAC_SCHEDULED_TX_ENABLE

#include "common/code_utils.hpp"
#include "instance/instance.hpp"

namespace ot {
namespace Mac {

//---------------------------------------------------------------------------------------------------------------------
// TxScheduler

SubMac::TxScheduler::TxScheduler(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mTask(aInstance)
    , mIsRunning(false)
{
}

void SubMac::TxScheduler::Start(void)
{
    VerifyOrExit(Get<SubMac>().RadioSupports(kCapScheduledTx));

    mIsRunning = true;
    mTask.Post();

exit:
    return;
}

void SubMac::TxScheduler::Stop(void)
{
    VerifyOrExit(mIsRunning);

    mIsRunning = false;
    mTask.Unpost();

exit:
    return;
}

void SubMac::TxScheduler::Update(void)
{
    if (mIsRunning)
    {
        mTask.Post();
    }
}

void SubMac::TxScheduler::CancelRequestBy(void *aContext)
{
    if (Get<SubMac>().mScheduledTransmitter.CancelRequestBy(aContext))
    {
        Update();
    }
}

void SubMac::TxScheduler::Schedule(void)
{
    if (mIsRunning)
    {
        SchedInfo info(GetInstance());

#if (OPENTHREAD_FTD || OPENTHREAD_MTD) && OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE
        Get<ThreadDirect::InitiatorManager>().DetermineNextTx(info);
#endif

        Get<SubMac>().mScheduledTransmitter.Schedule(info.GetRequest());
    }
}

//---------------------------------------------------------------------------------------------------------------------
// TxScheduler::SchedInfo

SubMac::TxScheduler::SchedInfo::SchedInfo(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mNow(Get<Radio::Radio>().GetNow())
    , mPriority(0)
{
}

void SubMac::TxScheduler::SchedInfo::Update(const Request &aRequest, uint8_t aPriority)
{
    // Selects `aRequest` if it has an earlier TX time than the current
    // candidate (breaking ties by higher `aPriority`).

    bool shouldReplace = false;

    VerifyOrExit(aRequest.IsSpecified());

    if (!mRequest.IsSpecified() || (aRequest.mTxTime < mRequest.mTxTime))
    {
        shouldReplace = true;
    }
    else if (aRequest.mTxTime == mRequest.mTxTime)
    {
        shouldReplace = (aPriority > mPriority);
    }

    if (shouldReplace)
    {
        mRequest  = aRequest;
        mPriority = aPriority;
    }

exit:
    return;
}

bool SubMac::TxScheduler::SchedInfo::KeepScheduledRequestBy(const void *aContext, uint8_t aPriority)
{
    // Checks if `aContext` already owns the currently scheduled TX in
    // `mScheduledTransmitter`. If so, keeps it as a candidate via `Update()`
    // and returns `true` (preserving an already-prepared or in-flight TX
    // unless an earlier or higher-priority request preempts it).

    const Request *request = Get<SubMac>().mScheduledTransmitter.GetScheduledRequest();
    bool           matched = false;

    if ((request != nullptr) && (request->mContext == aContext))
    {
        Update(*request, aPriority);
        matched = true;
    }

    return matched;
}

} // namespace Mac
} // namespace ot

#endif // OT_CONFIG_MAC_SCHEDULED_TX_ENABLE
