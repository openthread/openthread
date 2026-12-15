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
 *  ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR OTHERWISE
 *  ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *  POSSIBILITY OF SUCH DAMAGE.
 */

#include "test_platform.h"

#include <openthread/config.h>
#include <openthread/link.h>
#include <openthread/platform/radio.h>

#include "common/code_utils.hpp"
#include "instance/instance.hpp"

namespace ot {

static constexpr uint8_t  kScanChannel  = 11;
static constexpr uint16_t kScanDuration = 10;
static constexpr int8_t   kScanRssi     = -62;

static otRadioCaps  sRadioCaps          = OT_RADIO_CAPS_ENERGY_SCAN | OT_RADIO_CAPS_ACK_TIMEOUT;
static otError      sEnergyScanError    = OT_ERROR_NONE;
static bool         sSyncEnergyScanDone = false;
static uint32_t     sEnergyScanCalls    = 0;
static uint32_t     sSleepCalls         = 0;
static uint32_t     sReceiveCalls       = 0;
static uint32_t     sTransmitCalls      = 0;
static uint8_t      sTxPsdu[OT_RADIO_FRAME_MAX_SIZE];
static otRadioFrame sTxFrame;

static uint32_t sResultCount     = 0;
static bool     sScanCompleted   = false;
static uint8_t  sLastScanChannel = 0;
static int8_t   sLastScanRssi    = Radio::kInvalidRssi;

class UnitTester
{
public:
    using State = Mac::SubMac::State;

    static constexpr State kStateDisabled    = State::kStateDisabled;
    static constexpr State kStateSleep       = State::kStateSleep;
    static constexpr State kStateReceive     = State::kStateReceive;
    static constexpr State kStateCsmaBackoff = State::kStateCsmaBackoff;
    static constexpr State kStateTransmit    = State::kStateTransmit;
    static constexpr State kStateEnergyScan  = State::kStateEnergyScan;
#if OT_CONFIG_MAC_TARGET_TIME_RX_ENABLE
    static constexpr State kStateTimedReceive = State::kStateTimedReceive;
#endif

    static State GetState(const Mac::SubMac &aSubMac) { return aSubMac.mState; }
    static bool  IsTimerRunning(const Mac::SubMac &aSubMac) { return aSubMac.mTimer.IsRunning(); }
};

extern "C" {

otRadioCaps otPlatRadioGetCaps(otInstance *) { return sRadioCaps; }

otError otPlatRadioSleep(otInstance *)
{
    sSleepCalls++;
    return OT_ERROR_NONE;
}

otError otPlatRadioReceive(otInstance *, uint8_t)
{
    sReceiveCalls++;
    return OT_ERROR_NONE;
}

#if OT_CONFIG_MAC_TARGET_TIME_RX_ENABLE
otRadioTime64 otPlatRadioGetNow(otInstance *) { return 1000000ULL; }
#endif

otRadioFrame *otPlatRadioGetTransmitBuffer(otInstance *) { return &sTxFrame; }

otError otPlatRadioTransmit(otInstance *, otRadioFrame *)
{
    sTransmitCalls++;
    return OT_ERROR_NONE;
}

otError otPlatRadioEnergyScan(otInstance *aInstance, uint8_t, uint16_t)
{
    sEnergyScanCalls++;

    if (sSyncEnergyScanDone && (sEnergyScanError == OT_ERROR_NONE))
    {
        otPlatRadioEnergyScanDone(aInstance, kScanRssi);
    }

    return sEnergyScanError;
}

} // extern "C"

static void ResetState(otRadioCaps aCaps = OT_RADIO_CAPS_ENERGY_SCAN | OT_RADIO_CAPS_ACK_TIMEOUT)
{
    sRadioCaps          = aCaps;
    sEnergyScanError    = OT_ERROR_NONE;
    sSyncEnergyScanDone = false;
    sEnergyScanCalls    = 0;
    sSleepCalls         = 0;
    sReceiveCalls       = 0;
    sTransmitCalls      = 0;

    ClearAllBytes(sTxPsdu);
    ClearAllBytes(sTxFrame);
    sTxFrame.mPsdu = sTxPsdu;

    sResultCount     = 0;
    sScanCompleted   = false;
    sLastScanChannel = 0;
    sLastScanRssi    = Radio::kInvalidRssi;
}

static void HandleEnergyScanResult(otEnergyScanResult *aResult, void *)
{
    if (aResult == nullptr)
    {
        sScanCompleted = true;
    }
    else
    {
        sResultCount++;
        sLastScanChannel = aResult->mChannel;
        sLastScanRssi    = aResult->mMaxRssi;
    }
}

static void PrepareDummyTxFrame(Mac::SubMac &aSubMac)
{
    Mac::TxFrame &frame = aSubMac.GetTransmitFrame();

    frame.SetChannel(kScanChannel);
    frame.SetLength(5);
    frame.SetCsmaCaEnabled(true);
    frame.SetMaxCsmaBackoffs(2);
    frame.SetMaxFrameRetries(0);
    frame.SetIsSecurityProcessed(true);
}

void TestSpuriousEnergyScanDoneIgnored(void)
{
    Instance    *instance;
    Mac::SubMac *subMac;

    printf("TestSpuriousEnergyScanDoneIgnored()\n");

    // Disabled, sleep, receive, and CSMA backoff states (no hardware CSMA offload).
    ResetState(OT_RADIO_CAPS_ENERGY_SCAN | OT_RADIO_CAPS_ACK_TIMEOUT);
    instance = testInitInstance();
    subMac   = &instance->Get<Mac::SubMac>();

    // Disabled state must not transition to receive.
    SuccessOrQuit(subMac->Disable());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateDisabled);
    VerifyOrQuit(subMac->EnergyScan(kScanChannel, kScanDuration) == kErrorInvalidState);
    {
        uint32_t sleepCalls   = sSleepCalls;
        uint32_t receiveCalls = sReceiveCalls;

        otPlatRadioEnergyScanDone(instance, kScanRssi);
        VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateDisabled);
        VerifyOrQuit(sSleepCalls == sleepCalls);
        VerifyOrQuit(sReceiveCalls == receiveCalls);
    }
    VerifyOrQuit(subMac->EnergyScan(kScanChannel, kScanDuration) == kErrorInvalidState);

    SuccessOrQuit(subMac->Enable());
    SuccessOrQuit(subMac->Sleep());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);
    {
        uint32_t sleepCalls   = sSleepCalls;
        uint32_t receiveCalls = sReceiveCalls;

        otPlatRadioEnergyScanDone(instance, kScanRssi);
        VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);
        VerifyOrQuit(sSleepCalls == sleepCalls);
        VerifyOrQuit(sReceiveCalls == receiveCalls);
    }

    SuccessOrQuit(subMac->Receive(kScanChannel));
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateReceive);
    {
        uint32_t sleepCalls   = sSleepCalls;
        uint32_t receiveCalls = sReceiveCalls;

        otPlatRadioEnergyScanDone(instance, kScanRssi);
        VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateReceive);
        VerifyOrQuit(sSleepCalls == sleepCalls);
        VerifyOrQuit(sReceiveCalls == receiveCalls);
    }

    PrepareDummyTxFrame(*subMac);
    SuccessOrQuit(subMac->Send());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateCsmaBackoff);
    VerifyOrQuit(sTransmitCalls == 0);
    {
        uint32_t sleepCalls   = sSleepCalls;
        uint32_t receiveCalls = sReceiveCalls;

        otPlatRadioEnergyScanDone(instance, kScanRssi);
        VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateCsmaBackoff);
        VerifyOrQuit(sSleepCalls == sleepCalls);
        VerifyOrQuit(sReceiveCalls == receiveCalls);
        VerifyOrQuit(sTransmitCalls == 0);
    }

    testFreeInstance(instance);

    // Transmit state (hardware CSMA offload so `Send()` enters transmit immediately).
    ResetState(OT_RADIO_CAPS_ENERGY_SCAN | OT_RADIO_CAPS_ACK_TIMEOUT | OT_RADIO_CAPS_CSMA_BACKOFF);
    instance = testInitInstance();
    subMac   = &instance->Get<Mac::SubMac>();

    SuccessOrQuit(subMac->Enable());
    SuccessOrQuit(subMac->Receive(kScanChannel));
    PrepareDummyTxFrame(*subMac);
    SuccessOrQuit(subMac->Send());
    VerifyOrQuit(sTransmitCalls == 1);
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateTransmit);
    {
        uint32_t sleepCalls   = sSleepCalls;
        uint32_t receiveCalls = sReceiveCalls;

        otPlatRadioEnergyScanDone(instance, kScanRssi);
        VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateTransmit);
        VerifyOrQuit(sSleepCalls == sleepCalls);
        VerifyOrQuit(sReceiveCalls == receiveCalls);
    }

    testFreeInstance(instance);
}

void TestAsyncAndDuplicateEnergyScanDone(void)
{
    Instance    *instance;
    Mac::SubMac *subMac;

    printf("TestAsyncAndDuplicateEnergyScanDone()\n");

    ResetState();
    instance = testInitInstance();
    subMac   = &instance->Get<Mac::SubMac>();

    SuccessOrQuit(otLinkEnergyScan(instance, 1U << kScanChannel, kScanDuration, HandleEnergyScanResult, nullptr));
    otTaskletsProcess(instance);

    VerifyOrQuit(sEnergyScanCalls == 1);
    VerifyOrQuit(subMac->IsTransmittingOrScanning());
    VerifyOrQuit(!sScanCompleted);

    otPlatRadioEnergyScanDone(instance, kScanRssi);
    VerifyOrQuit(!subMac->IsTransmittingOrScanning());
    VerifyOrQuit(sResultCount == 1);
    VerifyOrQuit(sLastScanChannel == kScanChannel);
    VerifyOrQuit(sLastScanRssi == kScanRssi);
    VerifyOrQuit(sScanCompleted);

    // Duplicate trailing callback must be ignored.
    {
        UnitTester::State state        = UnitTester::GetState(*subMac);
        uint32_t          sleepCalls   = sSleepCalls;
        uint32_t          receiveCalls = sReceiveCalls;

        otPlatRadioEnergyScanDone(instance, kScanRssi);
        VerifyOrQuit(UnitTester::GetState(*subMac) == state);
        VerifyOrQuit(sSleepCalls == sleepCalls);
        VerifyOrQuit(sReceiveCalls == receiveCalls);
        VerifyOrQuit(sResultCount == 1);
    }

    testFreeInstance(instance);
}

void TestSyncEnergyScanDone(void)
{
    Instance    *instance;
    Mac::SubMac *subMac;

    printf("TestSyncEnergyScanDone()\n");

    ResetState();
    sSyncEnergyScanDone = true;

    instance = testInitInstance();
    subMac   = &instance->Get<Mac::SubMac>();

    SuccessOrQuit(otLinkEnergyScan(instance, 1U << kScanChannel, kScanDuration, HandleEnergyScanResult, nullptr));
    otTaskletsProcess(instance);

    VerifyOrQuit(sEnergyScanCalls == 1);
    VerifyOrQuit(!subMac->IsTransmittingOrScanning());
    VerifyOrQuit(sResultCount == 1);
    VerifyOrQuit(sLastScanChannel == kScanChannel);
    VerifyOrQuit(sLastScanRssi == kScanRssi);
    VerifyOrQuit(sScanCompleted);

    testFreeInstance(instance);
}

void TestFailedEnergyScanRestoresState(void)
{
    Instance    *instance;
    Mac::SubMac *subMac;

    printf("TestFailedEnergyScanRestoresState()\n");

    ResetState();
    sEnergyScanError = OT_ERROR_FAILED;

    instance = testInitInstance();
    subMac   = &instance->Get<Mac::SubMac>();

    SuccessOrQuit(subMac->Enable());
    SuccessOrQuit(subMac->Sleep());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);
    VerifyOrQuit(subMac->EnergyScan(kScanChannel, kScanDuration) == kErrorFailed);
    VerifyOrQuit(sEnergyScanCalls == 1);
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);

    // Subsequent spurious callback must be ignored since state was restored.
    {
        uint32_t sleepCalls   = sSleepCalls;
        uint32_t receiveCalls = sReceiveCalls;

        otPlatRadioEnergyScanDone(instance, kScanRssi);
        VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);
        VerifyOrQuit(sSleepCalls == sleepCalls);
        VerifyOrQuit(sReceiveCalls == receiveCalls);
    }

    SuccessOrQuit(subMac->Receive(kScanChannel));
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateReceive);
    VerifyOrQuit(subMac->EnergyScan(kScanChannel, kScanDuration) == kErrorFailed);
    VerifyOrQuit(sEnergyScanCalls == 2);
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateReceive);

    {
        uint32_t sleepCalls   = sSleepCalls;
        uint32_t receiveCalls = sReceiveCalls;

        otPlatRadioEnergyScanDone(instance, kScanRssi);
        VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateReceive);
        VerifyOrQuit(sSleepCalls == sleepCalls);
        VerifyOrQuit(sReceiveCalls == receiveCalls);
    }

    // A subsequent scan after failure succeeds once the radio stops failing.
    sEnergyScanError = OT_ERROR_NONE;
    SuccessOrQuit(subMac->EnergyScan(kScanChannel, kScanDuration));
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateEnergyScan);

    testFreeInstance(instance);
}

void TestSoftwareEnergyScanIgnoresPlatformDone(void)
{
    Instance    *instance;
    Mac::SubMac *subMac;
    uint32_t     sleepCalls;
    uint32_t     receiveCalls;

    printf("TestSoftwareEnergyScanIgnoresPlatformDone()\n");

    ResetState(OT_RADIO_CAPS_ACK_TIMEOUT);
    instance = testInitInstance();
    subMac   = &instance->Get<Mac::SubMac>();

    SuccessOrQuit(otLinkEnergyScan(instance, 1U << kScanChannel, kScanDuration, HandleEnergyScanResult, nullptr));
    otTaskletsProcess(instance);

    VerifyOrQuit(sEnergyScanCalls == 0);
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateEnergyScan);
    VerifyOrQuit(UnitTester::IsTimerRunning(*subMac));
    VerifyOrQuit(sResultCount == 0);
    VerifyOrQuit(!sScanCompleted);

    sleepCalls   = sSleepCalls;
    receiveCalls = sReceiveCalls;
    otPlatRadioEnergyScanDone(instance, kScanRssi);

    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateEnergyScan);
    VerifyOrQuit(UnitTester::IsTimerRunning(*subMac));
    VerifyOrQuit(sSleepCalls == sleepCalls);
    VerifyOrQuit(sReceiveCalls == receiveCalls);
    VerifyOrQuit(sResultCount == 0);
    VerifyOrQuit(!sScanCompleted);

    testFreeInstance(instance);
}

#if OT_CONFIG_MAC_TARGET_TIME_RX_ENABLE
void TestFailedEnergyScanRestoresTimedRx(void)
{
    Instance    *instance;
    Mac::SubMac *subMac;
    uint64_t     now;

    printf("TestFailedEnergyScanRestoresTimedRx()\n");

    ResetState();
    sEnergyScanError = OT_ERROR_FAILED;
    instance         = testInitInstance();
    subMac           = &instance->Get<Mac::SubMac>();
    now              = otPlatRadioGetNow(instance);

    // Pending timed RX while sleeping.
    SuccessOrQuit(subMac->Enable());
    SuccessOrQuit(subMac->Sleep());
    subMac->ReceiveAt(now + 100000, 10000, kScanChannel);
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);
    VerifyOrQuit(UnitTester::IsTimerRunning(*subMac));

    VerifyOrQuit(subMac->EnergyScan(kScanChannel, kScanDuration) == kErrorFailed);
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);
    VerifyOrQuit(UnitTester::IsTimerRunning(*subMac));

    // Active timed RX window.
    subMac->CancelPendingReceiveAt();
    subMac->ReceiveAt(now - 1000, 100000, kScanChannel);
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateTimedReceive);
    VerifyOrQuit(UnitTester::IsTimerRunning(*subMac));

    VerifyOrQuit(subMac->EnergyScan(kScanChannel, kScanDuration) == kErrorFailed);
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateTimedReceive);
    VerifyOrQuit(UnitTester::IsTimerRunning(*subMac));

    testFreeInstance(instance);
}
#endif

#if OPENTHREAD_CONFIG_MAC_FILTER_ENABLE
void TestRadioFilterEnergyScan(void)
{
    Instance    *instance;
    Mac::SubMac *subMac;

    printf("TestRadioFilterEnergyScan()\n");

    ResetState();
    instance = testInitInstance();
    subMac   = &instance->Get<Mac::SubMac>();

    subMac->SetRadioFilterEnabled(true);
    SuccessOrQuit(otLinkEnergyScan(instance, 1U << kScanChannel, kScanDuration, HandleEnergyScanResult, nullptr));
    otTaskletsProcess(instance);

    VerifyOrQuit(sEnergyScanCalls == 0);
    VerifyOrQuit(!subMac->IsTransmittingOrScanning());
    VerifyOrQuit(sResultCount == 0);
    VerifyOrQuit(sScanCompleted);

    testFreeInstance(instance);
}
#endif

} // namespace ot

int main(void)
{
    ot::TestSpuriousEnergyScanDoneIgnored();
    ot::TestAsyncAndDuplicateEnergyScanDone();
    ot::TestSyncEnergyScanDone();
    ot::TestFailedEnergyScanRestoresState();
    ot::TestSoftwareEnergyScanIgnoresPlatformDone();
#if OT_CONFIG_MAC_TARGET_TIME_RX_ENABLE
    ot::TestFailedEnergyScanRestoresTimedRx();
#endif
#if OPENTHREAD_CONFIG_MAC_FILTER_ENABLE
    ot::TestRadioFilterEnergyScan();
#endif

    printf("All tests passed!\n");
    return 0;
}
