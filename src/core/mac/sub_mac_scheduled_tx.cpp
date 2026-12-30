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
 *   This file implements the `SubMac` scheduled transmitter.
 */

#include "sub_mac.hpp"

#if OT_CONFIG_MAC_SCHEDULED_TX_ENABLE

#include "common/code_utils.hpp"
#include "instance/instance.hpp"

namespace ot {
namespace Mac {

RegisterLogModule("SubMac");

//---------------------------------------------------------------------------------------------------------------------
// ScheduledTransmitter

bool SubMac::ScheduledTransmitter::Request::operator==(const Request &aOther) const
{
    return (mTxTime == aOther.mTxTime) && (mPrepareCallback == aOther.mPrepareCallback) &&
           (mTxDoneCallback == aOther.mTxDoneCallback) && (mContext == aOther.mContext);
}

SubMac::ScheduledTransmitter::ScheduledTransmitter(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mState(kIdle)
{
}

void SubMac::ScheduledTransmitter::Reset(void)
{
    mState = kIdle;
    mRequest.Clear();
}

void SubMac::ScheduledTransmitter::Schedule(const Request &aRequest)
{
    VerifyOrExit(Get<SubMac>().IsEnabled());
    VerifyOrExit(Get<SubMac>().RadioSupports(kCapScheduledTx));

    if (!aRequest.IsSpecified())
    {
        Cancel();
        ExitNow();
    }

    if (IsActive())
    {
        VerifyOrExit(aRequest != mRequest);
    }

    switch (mState)
    {
    case kIdle:
        break;

    case kScheduled:
        if (Get<Radio::Radio>().CancelScheduledTx() == kErrorNone)
        {
            break;
        }

        [[fallthrough]];

    case kCanceling:
    case kCancelingAndPending:
        mState   = kCancelingAndPending;
        mRequest = aRequest;
        ExitNow();
    }

    mState = kIdle;
    mRequest.Clear();
    PrepareAndSchedule(aRequest);

exit:
    return;
}

void SubMac::ScheduledTransmitter::Cancel(void)
{
    switch (mState)
    {
    case kIdle:
    case kCanceling:
        break;

    case kScheduled:
        mState = (Get<Radio::Radio>().CancelScheduledTx() == kErrorNone) ? kIdle : kCanceling;
        mRequest.Clear();
        break;

    case kCancelingAndPending:
        mState = kCanceling;
        mRequest.Clear();
        break;
    }
}

bool SubMac::ScheduledTransmitter::CancelRequestBy(void *aContext)
{
    bool matched = false;

    if (IsActive() && (mRequest.mContext == aContext))
    {
        Cancel();
        matched = true;
    }

    return matched;
}

void SubMac::ScheduledTransmitter::PrepareAndSchedule(const Request &aRequest)
{
    Error    error;
    TxFrame *txFrame;

    VerifyOrExit(Get<SubMac>().IsEnabled());
    VerifyOrExit(Get<SubMac>().RadioSupports(kCapScheduledTx));
#if OPENTHREAD_CONFIG_MAC_FILTER_ENABLE
    VerifyOrExit(!Get<SubMac>().IsRadioFilterEnabled());
#endif

    VerifyOrExit(aRequest.IsSpecified());

    txFrame = &Get<Radio::Radio>().GetScheduledTxFrame();

    txFrame->SetLength(0);
    txFrame->SetChannel(0);
    txFrame->ClearAesKey();
    txFrame->SetTimestamp(aRequest.mTxTime);
    txFrame->SetIsARetransmission(false);
    txFrame->SetIsSecurityProcessed(false);
    txFrame->SetIsHeaderUpdated(false);
    txFrame->SetCsmaCaEnabled(true);
    txFrame->SetMaxCsmaBackoffs(0);
    txFrame->SetMaxFrameRetries(0);
    txFrame->ClearTargetTxTime();
    txFrame->SetTxPower(Radio::kInvalidPower);
    txFrame->SetCslIePresent(false);
#if OPENTHREAD_CONFIG_TIME_SYNC_ENABLE
    txFrame->SetTimeIeOffset(0);
#endif
#if OPENTHREAD_CONFIG_MULTI_RADIO
    txFrame->SetRadioType(Radio::kTypeIeee802154);
#endif

    SuccessOrExit(aRequest.mPrepareCallback(aRequest.mTxTime, *txFrame, aRequest.mContext));

    mState   = kScheduled;
    mRequest = aRequest;

    error = Get<Radio::Radio>().ScheduleTx(aRequest.mTxTime);
    LogWarnOnError(error, "Radio::ScheduleTx()");

    if (error != kErrorNone)
    {
        Reset();
    }

exit:
    return;
}

void SubMac::ScheduledTransmitter::HandleTxDone(RxFrame *aAckFrame, Error aError)
{
    State    prevState;
    Request  request;
    TxFrame *txFrame;

    VerifyOrExit(mState != kIdle);

    txFrame = &Get<Radio::Radio>().GetScheduledTxFrame();

    if ((aError == kErrorNone) || (aError == kErrorNoAck))
    {
        Get<SubMac>().mPcapCallback.InvokeIfSet(txFrame, /* aIsTx */ true);
    }

    prevState = mState;
    request   = mRequest;
    mState    = kIdle;
    mRequest.Clear();

    switch (prevState)
    {
    case kIdle:
    case kCanceling:
        break;

    case kScheduled:
        if (request.mTxDoneCallback != nullptr)
        {
            request.mTxDoneCallback(*txFrame, aAckFrame, aError, request.mContext);
        }
        break;

    case kCancelingAndPending:
        PrepareAndSchedule(request);
        break;
    }

    Get<SubMac>().mTxScheduler.HandleTxDone();

exit:
    return;
}

} // namespace Mac
} // namespace ot

#endif // OT_CONFIG_MAC_SCHEDULED_TX_ENABLE
