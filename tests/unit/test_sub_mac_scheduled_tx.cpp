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

#include "test_platform.h"

#include <openthread/config.h>
#include <openthread/tasklet.h>

#include "instance/instance.hpp"

namespace ot {

#if OT_CONFIG_MAC_SCHEDULED_TX_ENABLE

static otRadioCaps   sRadioCaps                = OT_RADIO_CAPS_SCHEDULED_TX;
static otRadioFrame  sScheduledTxFrame         = {};
static uint8_t       sScheduledTxPsdu[128]     = {};
static otRadioIeInfo sScheduledTxIeInfo        = {};
static uint32_t      sGetScheduledTxFrameCount = 0;
static uint32_t      sScheduleTxCount          = 0;
static uint32_t      sCancelScheduledTxCount   = 0;
static otRadioTime64 sLastScheduledTxTime      = 0;
static otError       sScheduleTxReturnError    = OT_ERROR_NONE;
static otError       sCancelReturnError        = OT_ERROR_NONE;
static bool          sSyncTxDoneInScheduleTx   = false;
static otError       sSyncTxDoneError          = OT_ERROR_ABORT;

static uint32_t            sPcapCount     = 0;
static bool                sPcapLastIsTx  = false;
static const otRadioFrame *sPcapLastFrame = nullptr;

extern "C" {

otRadioCaps otPlatRadioGetCaps(otInstance *) { return sRadioCaps; }

otRadioFrame *otPlatRadioGetScheduledTxFrame(otInstance *)
{
    sGetScheduledTxFrameCount++;

    return ((sRadioCaps & OT_RADIO_CAPS_SCHEDULED_TX) != 0) ? &sScheduledTxFrame : nullptr;
}

otError otPlatRadioScheduleTx(otInstance *aInstance, otRadioTime64 aTxTime)
{
    otError error = sScheduleTxReturnError;

    sScheduleTxCount++;
    sLastScheduledTxTime = aTxTime;

    if ((error == OT_ERROR_NONE) && sSyncTxDoneInScheduleTx)
    {
        sSyncTxDoneInScheduleTx = false;
        otPlatRadioScheduledTxDone(aInstance, nullptr, sSyncTxDoneError);
    }

    return error;
}

otError otPlatRadioCancelScheduledTx(otInstance *)
{
    sCancelScheduledTxCount++;
    return sCancelReturnError;
}

} // extern "C"

static void HandlePcap(const otRadioFrame *aFrame, bool aIsTx, void *aContext)
{
    OT_UNUSED_VARIABLE(aContext);

    sPcapCount++;
    sPcapLastFrame = aFrame;
    sPcapLastIsTx  = aIsTx;
}

static void ResetPlatformState(otRadioCaps aCaps = OT_RADIO_CAPS_SCHEDULED_TX)
{
    sRadioCaps = aCaps;

    ClearAllBytes(sScheduledTxFrame);
    ClearAllBytes(sScheduledTxPsdu);
    ClearAllBytes(sScheduledTxIeInfo);
    sScheduledTxFrame.mPsdu                 = sScheduledTxPsdu;
    sScheduledTxFrame.mInfo.mTxInfo.mIeInfo = &sScheduledTxIeInfo;

    sGetScheduledTxFrameCount = 0;
    sScheduleTxCount          = 0;
    sCancelScheduledTxCount   = 0;
    sLastScheduledTxTime      = 0;
    sScheduleTxReturnError    = OT_ERROR_NONE;
    sCancelReturnError        = OT_ERROR_NONE;
    sSyncTxDoneInScheduleTx   = false;
    sSyncTxDoneError          = OT_ERROR_ABORT;

    sPcapCount     = 0;
    sPcapLastIsTx  = false;
    sPcapLastFrame = nullptr;
}

class UnitTester
{
public:
    using ScheduledTransmitter = Mac::SubMac::ScheduledTransmitter;
    using Request              = ScheduledTransmitter::Request;
    using TxScheduler          = Mac::SubMac::TxScheduler;
    using SchedInfo            = TxScheduler::SchedInfo;

    struct Client
    {
        void Reset(void)
        {
            mPrepareCount       = 0;
            mLastPrepareTxTime  = 0;
            mPrepareReturnError = kErrorNone;
            mPrepareChannel     = 11;
            mPrepareLength      = 10;
            mVerifyBaseline     = true;
            mTxDoneCount        = 0;
            mLastTxDoneError    = kErrorNone;
            mLastTxDoneFrame    = nullptr;
            mLastTxDoneAckFrame = nullptr;
            mRescheduleOnTxDone = false;
            mTransmitter        = nullptr;
            mRescheduleRequest.Clear();
        }

        Request MakeRequest(Radio::Time64 aTxTime, bool aWithTxDoneCallback = true)
        {
            Request request;

            request.mTxTime          = aTxTime;
            request.mPrepareCallback = &HandlePrepareFrame;
            request.mTxDoneCallback  = aWithTxDoneCallback ? &HandleTxDone : nullptr;
            request.mContext         = this;

            return request;
        }

        static Error HandlePrepareFrame(Radio::Time64 aTxTime, Mac::TxFrame &aFrame, void *aContext)
        {
            Client &client = *static_cast<Client *>(aContext);

            client.mPrepareCount++;
            client.mLastPrepareTxTime = aTxTime;

            if (client.mVerifyBaseline)
            {
                VerifyOrQuit(aFrame.GetLength() == 0);
                VerifyOrQuit(aFrame.GetChannel() == 0);
                VerifyOrQuit(aFrame.GetRxChannelAfterTxDone() == 0);
                VerifyOrQuit(aFrame.mInfo.mTxInfo.mAesKey == nullptr);
                VerifyOrQuit(aFrame.GetTimestamp() == aTxTime);
                VerifyOrQuit(!aFrame.IsARetransmission());
                VerifyOrQuit(!aFrame.IsSecurityProcessed());
                VerifyOrQuit(!aFrame.IsHeaderUpdated());
                VerifyOrQuit(aFrame.IsCsmaCaEnabled());
                VerifyOrQuit(aFrame.GetMaxCsmaBackoffs() == 0);
                VerifyOrQuit(aFrame.GetMaxFrameRetries() == 0);
                VerifyOrQuit(!aFrame.IsTargetTxTimeSpecified());
                VerifyOrQuit(aFrame.mInfo.mTxInfo.mTxPower == Radio::kInvalidPower);
                VerifyOrQuit(!aFrame.IsCslIePresent());
#if OPENTHREAD_CONFIG_TIME_SYNC_ENABLE
                VerifyOrQuit(aFrame.GetTimeIeOffset() == 0);
#endif
#if OPENTHREAD_CONFIG_MULTI_RADIO
                VerifyOrQuit(aFrame.GetRadioType() == Radio::kTypeIeee802154);
#endif
            }

            aFrame.SetChannel(client.mPrepareChannel);
            aFrame.SetLength(client.mPrepareLength);

            return client.mPrepareReturnError;
        }

        static void HandleTxDone(Mac::TxFrame &aTxFrame, Mac::RxFrame *aAckFrame, Error aError, void *aContext)
        {
            Client &client = *static_cast<Client *>(aContext);

            client.mTxDoneCount++;
            client.mLastTxDoneError    = aError;
            client.mLastTxDoneFrame    = &aTxFrame;
            client.mLastTxDoneAckFrame = aAckFrame;

            if (client.mRescheduleOnTxDone)
            {
                client.mRescheduleOnTxDone = false;
                VerifyOrQuit(client.mTransmitter != nullptr);
                client.mTransmitter->Schedule(client.mRescheduleRequest);
            }
        }

        uint32_t              mPrepareCount;
        Radio::Time64         mLastPrepareTxTime;
        Error                 mPrepareReturnError;
        uint8_t               mPrepareChannel;
        uint16_t              mPrepareLength;
        bool                  mVerifyBaseline;
        uint32_t              mTxDoneCount;
        Error                 mLastTxDoneError;
        Mac::TxFrame         *mLastTxDoneFrame;
        Mac::RxFrame         *mLastTxDoneAckFrame;
        bool                  mRescheduleOnTxDone;
        ScheduledTransmitter *mTransmitter;
        Request               mRescheduleRequest;
    };

    static ScheduledTransmitter &GetTransmitter(Mac::SubMac &aSubMac) { return aSubMac.mScheduledTransmitter; }
    static TxScheduler          &GetTxScheduler(Mac::SubMac &aSubMac) { return aSubMac.mTxScheduler; }

    static void DirtyScheduledTxFrame(void)
    {
        static otMacKeyMaterial sDummyKey;

        sScheduledTxFrame.mLength                             = 42;
        sScheduledTxFrame.mChannel                            = 20;
        sScheduledTxFrame.mInfo.mTxInfo.mAesKey               = &sDummyKey;
        sScheduledTxFrame.mInfo.mTxInfo.mTimestamp            = 999999;
        sScheduledTxFrame.mInfo.mTxInfo.mIsARetx              = true;
        sScheduledTxFrame.mInfo.mTxInfo.mIsSecurityProcessed  = true;
        sScheduledTxFrame.mInfo.mTxInfo.mIsHeaderUpdated      = true;
        sScheduledTxFrame.mInfo.mTxInfo.mCsmaCaEnabled        = false;
        sScheduledTxFrame.mInfo.mTxInfo.mMaxCsmaBackoffs      = 4;
        sScheduledTxFrame.mInfo.mTxInfo.mMaxFrameRetries      = 3;
        sScheduledTxFrame.mInfo.mTxInfo.mTxDelay              = 500;
        sScheduledTxFrame.mInfo.mTxInfo.mTxDelayBaseTime      = 1000;
        sScheduledTxFrame.mInfo.mTxInfo.mRxChannelAfterTxDone = 15;
        sScheduledTxFrame.mInfo.mTxInfo.mTxPower              = 5;
        sScheduledTxFrame.mInfo.mTxInfo.mCslPresent           = true;
#if OPENTHREAD_CONFIG_TIME_SYNC_ENABLE
        sScheduledTxIeInfo.mTimeIeOffset = 7;
#endif
#if OPENTHREAD_CONFIG_MULTI_RADIO
        sScheduledTxFrame.mRadioType = Radio::kTypeTrel;
#endif
    }

    static void TestBasicScheduleAndTxDone(void)
    {
        Instance             *instance;
        Mac::SubMac          *subMac;
        ScheduledTransmitter *tx;
        Client                client;
        Request               request;
        otRadioFrame          ackFrame;

        printf("TestBasicScheduleAndTxDone()\n");
        ResetPlatformState();

        instance = testInitInstance();
        subMac   = &instance->Get<Mac::SubMac>();
        tx       = &GetTransmitter(*subMac);

        SuccessOrQuit(subMac->Enable());
        subMac->SetPcapCallback(&HandlePcap, nullptr);

        VerifyOrQuit(!tx->IsActive());

        // Dirty all fields of the scheduled TX frame to verify baseline initialization.
        DirtyScheduledTxFrame();

        client.Reset();
        request = client.MakeRequest(100000);
        tx->Schedule(request);

        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 100000);
        VerifyOrQuit(client.mPrepareCount == 1);
        VerifyOrQuit(client.mLastPrepareTxTime == 100000);
        VerifyOrQuit(sScheduleTxCount == 1);
        VerifyOrQuit(sLastScheduledTxTime == 100000);
        VerifyOrQuit(sPcapCount == 0);

        // Complete with kErrorNone and an ACK frame.
        ClearAllBytes(ackFrame);
        otPlatRadioScheduledTxDone(instance, &ackFrame, OT_ERROR_NONE);

        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client.mTxDoneCount == 1);
        VerifyOrQuit(client.mLastTxDoneError == kErrorNone);
        VerifyOrQuit(client.mLastTxDoneFrame == &sScheduledTxFrame);
        VerifyOrQuit(client.mLastTxDoneAckFrame == &ackFrame);
        VerifyOrQuit(sPcapCount == 1);
        VerifyOrQuit(sPcapLastFrame == &sScheduledTxFrame);
        VerifyOrQuit(sPcapLastIsTx);

        // Complete with kErrorNoAck (PCAP should still be invoked).
        request = client.MakeRequest(200000);
        tx->Schedule(request);
        VerifyOrQuit(tx->IsActive());

        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NO_ACK);

        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client.mTxDoneCount == 2);
        VerifyOrQuit(client.mLastTxDoneError == kErrorNoAck);
        VerifyOrQuit(client.mLastTxDoneAckFrame == nullptr);
        VerifyOrQuit(sPcapCount == 2);

        // Complete with kErrorAbort (PCAP should NOT be invoked).
        request = client.MakeRequest(300000);
        tx->Schedule(request);
        VerifyOrQuit(tx->IsActive());

        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_ABORT);

        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client.mTxDoneCount == 3);
        VerifyOrQuit(client.mLastTxDoneError == kErrorAbort);
        VerifyOrQuit(sPcapCount == 2);

        // Schedule with null TxDoneCallback.
        request = client.MakeRequest(400000, /* aWithTxDoneCallback */ false);
        tx->Schedule(request);
        VerifyOrQuit(tx->IsActive());

        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);

        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client.mTxDoneCount == 3);
        VerifyOrQuit(sPcapCount == 3);

        testFreeInstance(instance);
    }

    static void TestDisabledAndUnsupportedRadio(void)
    {
        Instance             *instance;
        Mac::SubMac          *subMac;
        ScheduledTransmitter *tx;
        Client                client;
        Request               request;

        printf("TestDisabledAndUnsupportedRadio()\n");

        // SubMac disabled.
        ResetPlatformState(OT_RADIO_CAPS_SCHEDULED_TX);
        instance = testInitInstance();
        subMac   = &instance->Get<Mac::SubMac>();
        tx       = &GetTransmitter(*subMac);

        SuccessOrQuit(subMac->Disable());

        client.Reset();
        request = client.MakeRequest(100000);
        tx->Schedule(request);

        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client.mPrepareCount == 0);
        VerifyOrQuit(sScheduleTxCount == 0);
        VerifyOrQuit(sGetScheduledTxFrameCount == 0);

        // Spurious HandleTxDone while idle must not touch GetScheduledTxFrame().
        tx->HandleTxDone(nullptr, kErrorNone);
        VerifyOrQuit(sGetScheduledTxFrameCount == 0);

        testFreeInstance(instance);

        // Radio does not support OT_RADIO_CAPS_SCHEDULED_TX.
        ResetPlatformState(OT_RADIO_CAPS_NONE);
        instance = testInitInstance();
        subMac   = &instance->Get<Mac::SubMac>();
        tx       = &GetTransmitter(*subMac);

        SuccessOrQuit(subMac->Enable());

        client.Reset();
        request = client.MakeRequest(100000);
        tx->Schedule(request);

        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client.mPrepareCount == 0);
        VerifyOrQuit(sScheduleTxCount == 0);
        VerifyOrQuit(sGetScheduledTxFrameCount == 0);

        // Spurious HandleTxDone when unsupported must not dereference null scheduled TX frame.
        tx->HandleTxDone(nullptr, kErrorAbort);
        VerifyOrQuit(sGetScheduledTxFrameCount == 0);

        testFreeInstance(instance);

#if OPENTHREAD_CONFIG_MAC_FILTER_ENABLE
        // Radio filter enabled suppresses scheduled TX.
        ResetPlatformState(OT_RADIO_CAPS_SCHEDULED_TX);
        instance = testInitInstance();
        subMac   = &instance->Get<Mac::SubMac>();
        tx       = &GetTransmitter(*subMac);

        SuccessOrQuit(subMac->Enable());
        subMac->SetRadioFilterEnabled(true);

        client.Reset();
        request = client.MakeRequest(100000);
        tx->Schedule(request);

        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client.mPrepareCount == 0);
        VerifyOrQuit(sScheduleTxCount == 0);
        VerifyOrQuit(sGetScheduledTxFrameCount == 0);

        subMac->SetRadioFilterEnabled(false);
        tx->Schedule(request);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(sScheduleTxCount == 1);

        testFreeInstance(instance);
#endif
    }

    static void TestDuplicateAndUnspecifiedRequest(void)
    {
        Instance             *instance;
        Mac::SubMac          *subMac;
        ScheduledTransmitter *tx;
        Client                client;
        Request               request;
        Request               emptyRequest;

        printf("TestDuplicateAndUnspecifiedRequest()\n");
        ResetPlatformState();

        instance = testInitInstance();
        subMac   = &instance->Get<Mac::SubMac>();
        tx       = &GetTransmitter(*subMac);

        SuccessOrQuit(subMac->Enable());

        // Unspecified request while idle is a no-op.
        VerifyOrQuit(!emptyRequest.IsSpecified());
        tx->Schedule(emptyRequest);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sScheduleTxCount == 0);
        VerifyOrQuit(sCancelScheduledTxCount == 0);

        // Schedule a valid request.
        client.Reset();
        request = client.MakeRequest(500000);
        tx->Schedule(request);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(client.mPrepareCount == 1);
        VerifyOrQuit(sScheduleTxCount == 1);

        // Scheduling the exact same request again is a no-op.
        tx->Schedule(request);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(client.mPrepareCount == 1);
        VerifyOrQuit(sScheduleTxCount == 1);
        VerifyOrQuit(sCancelScheduledTxCount == 0);

        // Scheduling an unspecified request cancels the active schedule.
        tx->Schedule(emptyRequest);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 1);
        VerifyOrQuit(sScheduleTxCount == 1);

        testFreeInstance(instance);
    }

    static void TestCancelImmediateAndBusy(void)
    {
        Instance             *instance;
        Mac::SubMac          *subMac;
        ScheduledTransmitter *tx;
        Client                client;
        Request               request;

        printf("TestCancelImmediateAndBusy()\n");
        ResetPlatformState();

        instance = testInitInstance();
        subMac   = &instance->Get<Mac::SubMac>();
        tx       = &GetTransmitter(*subMac);

        SuccessOrQuit(subMac->Enable());
        subMac->SetPcapCallback(&HandlePcap, nullptr);

        // Cancel while idle is a no-op.
        tx->Cancel();
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 0);

        // Immediate cancel (CancelScheduledTx returns kErrorNone).
        client.Reset();
        request = client.MakeRequest(100000);
        tx->Schedule(request);
        VerifyOrQuit(tx->IsActive());

        sCancelReturnError = OT_ERROR_NONE;
        tx->Cancel();
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 1);

        // Redundant cancel after immediate cancel is a no-op.
        tx->Cancel();
        VerifyOrQuit(sCancelScheduledTxCount == 1);

        // Async cancel (CancelScheduledTx returns kErrorBusy).
        request = client.MakeRequest(200000);
        tx->Schedule(request);
        VerifyOrQuit(tx->IsActive());

        sCancelReturnError = OT_ERROR_BUSY;
        tx->Cancel();
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 2);

        // Second cancel while already canceling is a no-op.
        tx->Cancel();
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 2);

        // When TX finishes after busy cancel, TxDoneCallback is suppressed but PCAP still fires on kErrorNone.
        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client.mTxDoneCount == 0);
        VerifyOrQuit(sPcapCount == 1);

        testFreeInstance(instance);
    }

    static void TestReplaceScheduledImmediateAndBusy(void)
    {
        Instance             *instance;
        Mac::SubMac          *subMac;
        ScheduledTransmitter *tx;
        Client                client1;
        Client                client2;
        Client                client3;
        Request               req1;
        Request               req2;
        Request               req3;

        printf("TestReplaceScheduledImmediateAndBusy()\n");
        ResetPlatformState();

        instance = testInitInstance();
        subMac   = &instance->Get<Mac::SubMac>();
        tx       = &GetTransmitter(*subMac);

        SuccessOrQuit(subMac->Enable());

        client1.Reset();
        client2.Reset();
        client3.Reset();

        // 1. Immediate replacement (CancelScheduledTx returns kErrorNone).
        req1 = client1.MakeRequest(100000);
        req2 = client2.MakeRequest(200000);

        tx->Schedule(req1);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 100000);
        VerifyOrQuit(client1.mPrepareCount == 1);
        VerifyOrQuit(sScheduleTxCount == 1);

        sCancelReturnError = OT_ERROR_NONE;
        tx->Schedule(req2);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 200000);
        VerifyOrQuit(sCancelScheduledTxCount == 1);
        VerifyOrQuit(client2.mPrepareCount == 1);
        VerifyOrQuit(sScheduleTxCount == 2);
        VerifyOrQuit(sLastScheduledTxTime == 200000);

        // 2. Replacement when cancel returns kErrorBusy (kCancelingAndPending).
        sCancelReturnError = OT_ERROR_BUSY;
        req3               = client3.MakeRequest(300000);

        tx->Schedule(req3);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 300000);
        VerifyOrQuit(sCancelScheduledTxCount == 2);
        VerifyOrQuit(client3.mPrepareCount == 0);
        VerifyOrQuit(sScheduleTxCount == 2);

        // Scheduling the same pending request again is a no-op.
        tx->Schedule(req3);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 2);
        VerifyOrQuit(client3.mPrepareCount == 0);

        // Replacing the pending request while in kCancelingAndPending updates mRequest without canceling again.
        req1 = client1.MakeRequest(400000);
        tx->Schedule(req1);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 400000);
        VerifyOrQuit(sCancelScheduledTxCount == 2);
        VerifyOrQuit(client1.mPrepareCount == 1);
        VerifyOrQuit(sScheduleTxCount == 2);

        // Original TX completes: client2's TxDoneCallback is suppressed, and pending req1 is prepared and scheduled.
        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
        VerifyOrQuit(client2.mTxDoneCount == 0);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 400000);
        VerifyOrQuit(client1.mPrepareCount == 2);
        VerifyOrQuit(sScheduleTxCount == 3);
        VerifyOrQuit(sLastScheduledTxTime == 400000);

        // Complete req1.
        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client1.mTxDoneCount == 1);

        // 3. Cancel while in kCancelingAndPending transitions to kCanceling.
        sCancelReturnError = OT_ERROR_BUSY;
        tx->Schedule(req2);
        tx->Schedule(req3);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 3);

        tx->Cancel();
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 3);

        // Now schedule a new request while in kCanceling (transitions back to kCancelingAndPending).
        tx->Schedule(req3);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 300000);
        VerifyOrQuit(sCancelScheduledTxCount == 3);
        VerifyOrQuit(client3.mPrepareCount == 0);

        // Cancel again and complete: neither req2 nor req3 should fire.
        tx->Cancel();
        VerifyOrQuit(!tx->IsActive());
        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_ABORT);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client2.mTxDoneCount == 0);
        VerifyOrQuit(client3.mPrepareCount == 0);
        VerifyOrQuit(client3.mTxDoneCount == 0);

        testFreeInstance(instance);
    }

    static void TestPrepareErrorAndScheduleError(void)
    {
        Instance             *instance;
        Mac::SubMac          *subMac;
        ScheduledTransmitter *tx;
        Client                client1;
        Client                client2;
        Request               req1;
        Request               req2;

        printf("TestPrepareErrorAndScheduleError()\n");
        ResetPlatformState();

        instance = testInitInstance();
        subMac   = &instance->Get<Mac::SubMac>();
        tx       = &GetTransmitter(*subMac);

        SuccessOrQuit(subMac->Enable());

        // 1. PrepareFrameCallback returns error while idle.
        client1.Reset();
        client1.mPrepareReturnError = kErrorAbort;
        req1                        = client1.MakeRequest(100000);

        tx->Schedule(req1);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client1.mPrepareCount == 1);
        VerifyOrQuit(sScheduleTxCount == 0);

        // 2. Replace active request when new PrepareFrameCallback fails (immediate cancel).
        client1.mPrepareReturnError = kErrorNone;
        tx->Schedule(req1);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(sScheduleTxCount == 1);

        client2.Reset();
        client2.mPrepareReturnError = kErrorAbort;
        req2                        = client2.MakeRequest(200000);

        tx->Schedule(req2);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 1);
        VerifyOrQuit(client2.mPrepareCount == 1);
        VerifyOrQuit(sScheduleTxCount == 1);

        // 3. otPlatRadioScheduleTx() returns an error: state resets to idle.
        sScheduleTxReturnError = OT_ERROR_INVALID_STATE;
        tx->Schedule(req1);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sScheduleTxCount == 2);

        // Subsequent schedule succeeds once radio accepts it.
        sScheduleTxReturnError = OT_ERROR_NONE;
        tx->Schedule(req1);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(sScheduleTxCount == 3);
        tx->Cancel();
        VerifyOrQuit(!tx->IsActive());

        // 4. Synchronous otPlatRadioScheduledTxDone() from inside otPlatRadioScheduleTx() with re-entrant reschedule.
        client1.Reset();
        client2.Reset();
        req1                        = client1.MakeRequest(300000);
        req2                        = client2.MakeRequest(400000);
        client1.mRescheduleOnTxDone = true;
        client1.mTransmitter        = tx;
        client1.mRescheduleRequest  = req2;

        sSyncTxDoneInScheduleTx = true;
        sSyncTxDoneError        = OT_ERROR_ABORT;
        tx->Schedule(req1);

        VerifyOrQuit(client1.mTxDoneCount == 1);
        VerifyOrQuit(client1.mLastTxDoneError == kErrorAbort);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 400000);
        VerifyOrQuit(client2.mPrepareCount == 1);

        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client2.mTxDoneCount == 1);
        VerifyOrQuit(client2.mLastTxDoneError == kErrorNone);

        testFreeInstance(instance);
    }

    static void TestSubMacDisableResetsState(void)
    {
        Instance             *instance;
        Mac::SubMac          *subMac;
        ScheduledTransmitter *tx;
        Client                client1;
        Client                client2;

        printf("TestSubMacDisableResetsState()\n");
        ResetPlatformState();

        instance = testInitInstance();
        subMac   = &instance->Get<Mac::SubMac>();
        tx       = &GetTransmitter(*subMac);

        SuccessOrQuit(subMac->Enable());

        client1.Reset();
        client2.Reset();

        // Enter kCancelingAndPending, then disable SubMac.
        sCancelReturnError = OT_ERROR_BUSY;
        tx->Schedule(client1.MakeRequest(100000));
        tx->Schedule(client2.MakeRequest(200000));
        VerifyOrQuit(tx->IsActive());

        SuccessOrQuit(subMac->Disable());
        VerifyOrQuit(!tx->IsActive());

        // Late TX done after Disable() is ignored.
        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client1.mTxDoneCount == 0);
        VerifyOrQuit(client2.mPrepareCount == 0);

        testFreeInstance(instance);
    }

    static void TestReentrantScheduleFromTxDone(void)
    {
        Instance             *instance;
        Mac::SubMac          *subMac;
        ScheduledTransmitter *tx;
        Client                client1;
        Client                client2;
        Request               req1;
        Request               req2;

        printf("TestReentrantScheduleFromTxDone()\n");
        ResetPlatformState();

        instance = testInitInstance();
        subMac   = &instance->Get<Mac::SubMac>();
        tx       = &GetTransmitter(*subMac);

        SuccessOrQuit(subMac->Enable());

        client1.Reset();
        client2.Reset();

        req1                        = client1.MakeRequest(100000);
        req2                        = client2.MakeRequest(200000);
        client1.mRescheduleOnTxDone = true;
        client1.mTransmitter        = tx;
        client1.mRescheduleRequest  = req2;

        tx->Schedule(req1);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 100000);

        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);

        VerifyOrQuit(client1.mTxDoneCount == 1);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 200000);
        VerifyOrQuit(client2.mPrepareCount == 1);
        VerifyOrQuit(sScheduleTxCount == 2);
        VerifyOrQuit(sLastScheduledTxTime == 200000);

        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client2.mTxDoneCount == 1);

        testFreeInstance(instance);
    }

    static void TestTxSchedulerSchedInfo(void)
    {
        Instance *instance;
        Client    client1;
        Client    client2;
        Client    client3;
        Request   emptyReq;
        Request   req1;
        Request   req2;
        Request   req3;

        printf("TestTxSchedulerSchedInfo()\n");
        ResetPlatformState();

        instance = testInitInstance();

        client1.Reset();
        client2.Reset();
        client3.Reset();

        {
            SchedInfo info(*instance);

            VerifyOrQuit(!info.GetRequest().IsSpecified());
            VerifyOrQuit(info.GetNow() == instance->Get<Radio::Radio>().GetNow());

            // Unspecified request is ignored.
            info.Update(emptyReq, 255);
            VerifyOrQuit(!info.GetRequest().IsSpecified());

            // First specified request is selected.
            req1 = client1.MakeRequest(200000);
            info.Update(req1, 10);
            VerifyOrQuit(info.GetRequest() == req1);

            // Later txTime does not replace earlier txTime even with higher priority.
            req2 = client2.MakeRequest(300000);
            info.Update(req2, 200);
            VerifyOrQuit(info.GetRequest() == req1);

            // Equal txTime with lower or equal priority does not replace.
            req2 = client2.MakeRequest(200000);
            info.Update(req2, 5);
            VerifyOrQuit(info.GetRequest() == req1);
            info.Update(req2, 10);
            VerifyOrQuit(info.GetRequest() == req1);

            // Equal txTime with higher priority replaces.
            info.Update(req2, 11);
            VerifyOrQuit(info.GetRequest() == req2);

            // Earlier txTime replaces even with lower priority.
            req3 = client3.MakeRequest(100000);
            info.Update(req3, 0);
            VerifyOrQuit(info.GetRequest() == req3);
        }

        testFreeInstance(instance);
    }

    static void TestTxSchedulerTaskAndLifecycle(void)
    {
        Instance             *instance;
        Mac::SubMac          *subMac;
        ScheduledTransmitter *tx;
        TxScheduler          *scheduler;
        Client                client1;

        printf("TestTxSchedulerTaskAndLifecycle()\n");
        ResetPlatformState();

        instance  = testInitInstance();
        subMac    = &instance->Get<Mac::SubMac>();
        tx        = &GetTransmitter(*subMac);
        scheduler = &GetTxScheduler(*subMac);

        client1.Reset();

        // Drain any initial tasklets posted during `testInitInstance()`, then start from disabled state.
        while (otTaskletsArePending(instance))
        {
            otTaskletsProcess(instance);
        }

        SuccessOrQuit(subMac->Disable());
        VerifyOrQuit(!otTaskletsArePending(instance));

        // Enable posts the scheduler tasklet.
        SuccessOrQuit(subMac->Enable());
        VerifyOrQuit(otTaskletsArePending(instance));
        otTaskletsProcess(instance);
        VerifyOrQuit(!otTaskletsArePending(instance));
        VerifyOrQuit(!tx->IsActive());

        // `Update()` posts the tasklet; running it with no users cancels any active scheduled TX.
        tx->Schedule(client1.MakeRequest(100000));
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 0);

        scheduler->Update();
        VerifyOrQuit(otTaskletsArePending(instance));
        otTaskletsProcess(instance);
        VerifyOrQuit(!otTaskletsArePending(instance));
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 1);

        // `Disable()` unposts any pending scheduler tasklet, and `Update()` while disabled does not post.
        scheduler->Update();
        VerifyOrQuit(otTaskletsArePending(instance));
        SuccessOrQuit(subMac->Disable());
        VerifyOrQuit(!otTaskletsArePending(instance));
        scheduler->Update();
        VerifyOrQuit(!otTaskletsArePending(instance));
        otTaskletsProcess(instance);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 1);

        // Re-enable and verify `HandleTxDone()` posts the scheduler tasklet.
        SuccessOrQuit(subMac->Enable());
        VerifyOrQuit(otTaskletsArePending(instance));
        otTaskletsProcess(instance);
        VerifyOrQuit(!otTaskletsArePending(instance));

        tx->Schedule(client1.MakeRequest(200000));
        VerifyOrQuit(tx->IsActive());

        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
        VerifyOrQuit(client1.mTxDoneCount == 1);
        VerifyOrQuit(otTaskletsArePending(instance));
        otTaskletsProcess(instance);
        VerifyOrQuit(!otTaskletsArePending(instance));

        testFreeInstance(instance);

        // When radio does not support `kCapScheduledTx`, `Enable()` and `Update()` do not post the tasklet.
        ResetPlatformState();
        sRadioCaps = OT_RADIO_CAPS_NONE;

        instance  = testInitInstance();
        subMac    = &instance->Get<Mac::SubMac>();
        scheduler = &GetTxScheduler(*subMac);

        while (otTaskletsArePending(instance))
        {
            otTaskletsProcess(instance);
        }

        SuccessOrQuit(subMac->Disable());
        VerifyOrQuit(!otTaskletsArePending(instance));

        SuccessOrQuit(subMac->Enable());
        VerifyOrQuit(!otTaskletsArePending(instance));

        scheduler->Update();
        VerifyOrQuit(!otTaskletsArePending(instance));

        testFreeInstance(instance);
    }

    static void TestCancelRequestBy(void)
    {
        Instance             *instance;
        Mac::SubMac          *subMac;
        ScheduledTransmitter *tx;
        TxScheduler          *scheduler;
        Client                client1;
        Client                client2;

        printf("TestCancelRequestBy()\n");
        ResetPlatformState();

        instance  = testInitInstance();
        subMac    = &instance->Get<Mac::SubMac>();
        tx        = &GetTransmitter(*subMac);
        scheduler = &GetTxScheduler(*subMac);

        client1.Reset();
        client2.Reset();

        SuccessOrQuit(subMac->Enable());

        while (otTaskletsArePending(instance))
        {
            otTaskletsProcess(instance);
        }

        // Idle state: `CancelRequestBy()` is a no-op and does not post the scheduler tasklet.
        VerifyOrQuit(!tx->CancelRequestBy(&client1));
        VerifyOrQuit(!tx->CancelRequestBy(nullptr));
        scheduler->CancelRequestBy(&client1);
        scheduler->CancelRequestBy(nullptr);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 0);
        VerifyOrQuit(!otTaskletsArePending(instance));

        // Scheduled state: non-matching context is a no-op, while matching context cancels and posts the tasklet.
        tx->Schedule(client1.MakeRequest(100000));
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 100000);

        scheduler->CancelRequestBy(&client2);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 100000);
        VerifyOrQuit(sCancelScheduledTxCount == 0);
        VerifyOrQuit(!otTaskletsArePending(instance));

        sCancelReturnError = OT_ERROR_NONE;
        scheduler->CancelRequestBy(&client1);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 1);
        VerifyOrQuit(otTaskletsArePending(instance));
        otTaskletsProcess(instance);
        VerifyOrQuit(!otTaskletsArePending(instance));

        // Scheduled state with busy cancel: suppresses `TxDoneCallback` for the canceled context.
        tx->Schedule(client1.MakeRequest(200000));
        VerifyOrQuit(tx->IsActive());

        sCancelReturnError = OT_ERROR_BUSY;
        scheduler->CancelRequestBy(&client1);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(sCancelScheduledTxCount == 2);
        VerifyOrQuit(otTaskletsArePending(instance));
        otTaskletsProcess(instance);
        VerifyOrQuit(!otTaskletsArePending(instance));

        // While already in `kCanceling`, `CancelRequestBy()` is a no-op.
        VerifyOrQuit(!tx->CancelRequestBy(nullptr));
        scheduler->CancelRequestBy(&client1);
        scheduler->CancelRequestBy(nullptr);
        VerifyOrQuit(sCancelScheduledTxCount == 2);
        VerifyOrQuit(!otTaskletsArePending(instance));

        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client1.mTxDoneCount == 0);
        VerifyOrQuit(otTaskletsArePending(instance));
        otTaskletsProcess(instance);
        VerifyOrQuit(!otTaskletsArePending(instance));

        // `kCancelingAndPending` state: `client1` busy-canceling, `client2` pending.
        tx->Schedule(client1.MakeRequest(300000));
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(client1.mPrepareCount == 3);

        sCancelReturnError = OT_ERROR_BUSY;
        tx->Schedule(client2.MakeRequest(400000));
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 400000);
        VerifyOrQuit(sCancelScheduledTxCount == 3);
        VerifyOrQuit(client2.mPrepareCount == 0);

        // Non-matching context (`client1`) leaves pending `client2` intact.
        scheduler->CancelRequestBy(&client1);
        VerifyOrQuit(tx->IsActive());
        VerifyOrQuit(tx->GetTxTime() == 400000);
        VerifyOrQuit(!otTaskletsArePending(instance));

        // Matching pending context (`client2`) drops pending request and posts the tasklet.
        scheduler->CancelRequestBy(&client2);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(otTaskletsArePending(instance));
        otTaskletsProcess(instance);
        VerifyOrQuit(!otTaskletsArePending(instance));

        // When `client1` TX completes, neither `client1` TxDone nor `client2` Prepare is invoked.
        otPlatRadioScheduledTxDone(instance, nullptr, OT_ERROR_NONE);
        VerifyOrQuit(!tx->IsActive());
        VerifyOrQuit(client1.mTxDoneCount == 0);
        VerifyOrQuit(client2.mPrepareCount == 0);
        VerifyOrQuit(client2.mTxDoneCount == 0);

        testFreeInstance(instance);
    }
};

#endif // OT_CONFIG_MAC_SCHEDULED_TX_ENABLE

} // namespace ot

int main(void)
{
#if OT_CONFIG_MAC_SCHEDULED_TX_ENABLE
    ot::UnitTester::TestBasicScheduleAndTxDone();
    ot::UnitTester::TestDisabledAndUnsupportedRadio();
    ot::UnitTester::TestDuplicateAndUnspecifiedRequest();
    ot::UnitTester::TestCancelImmediateAndBusy();
    ot::UnitTester::TestReplaceScheduledImmediateAndBusy();
    ot::UnitTester::TestPrepareErrorAndScheduleError();
    ot::UnitTester::TestSubMacDisableResetsState();
    ot::UnitTester::TestReentrantScheduleFromTxDone();
    ot::UnitTester::TestTxSchedulerSchedInfo();
    ot::UnitTester::TestTxSchedulerTaskAndLifecycle();
    ot::UnitTester::TestCancelRequestBy();

    printf("All tests passed!\n");
#else
    printf("Scheduled TX feature is not enabled\n");
#endif

    return 0;
}
