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
#include <openthread/ip6.h>
#include <openthread/link.h>
#include <openthread/link_raw.h>
#include <openthread/tasklet.h>
#include <openthread/thread.h>
#include <openthread/platform/alarm-milli.h>
#include <openthread/platform/radio.h>

#include "common/code_utils.hpp"
#include "instance/instance.hpp"

namespace ot {

#if OPENTHREAD_CONFIG_LINK_RAW_ENABLE

static constexpr uint8_t  kChannel      = 11;
static constexpr uint16_t kScanDuration = 10;
static constexpr int8_t   kScanRssi     = -62;

static otRadioCaps  sRadioCaps     = OT_RADIO_CAPS_ENERGY_SCAN | OT_RADIO_CAPS_ACK_TIMEOUT;
static uint32_t     sEnableCalls   = 0;
static uint32_t     sDisableCalls  = 0;
static uint32_t     sTransmitCalls = 0;
static uint8_t      sTxPsdu[OT_RADIO_FRAME_MAX_SIZE];
static otRadioFrame sTxFrame;

static bool     sAlarmMilliOn = false;
static uint32_t sAlarmMilliT0 = 0;
static uint32_t sAlarmMilliDt = 0;
static uint32_t sNowMilli     = 1000;

static uint32_t sLinkRawRxDoneCount1        = 0;
static uint32_t sLinkRawRxDoneCount2        = 0;
static uint32_t sLinkRawTxDoneCount         = 0;
static uint32_t sLinkRawEnergyScanDoneCount = 0;
static uint32_t sActiveScanDoneCount        = 0;
static uint32_t sEnergyScanDoneCount        = 0;
static bool     sEnableLinkRawInScanDone    = false;
static otError  sEnableLinkRawInScanError   = OT_ERROR_FAILED;

static otLinkRawReceiveDone sScanDoneCallback = nullptr;

class UnitTester
{
public:
    using State = Mac::SubMac::State;

    static constexpr State kStateDisabled   = State::kStateDisabled;
    static constexpr State kStateSleep      = State::kStateSleep;
    static constexpr State kStateReceive    = State::kStateReceive;
    static constexpr State kStateTransmit   = State::kStateTransmit;
    static constexpr State kStateEnergyScan = State::kStateEnergyScan;

    static State GetState(const Mac::SubMac &aSubMac) { return aSubMac.mState; }
};

extern "C" {

otRadioCaps otPlatRadioGetCaps(otInstance *) { return sRadioCaps; }

otError otPlatRadioEnable(otInstance *)
{
    sEnableCalls++;
    return OT_ERROR_NONE;
}

otError otPlatRadioDisable(otInstance *)
{
    sDisableCalls++;
    return OT_ERROR_NONE;
}

otError otPlatRadioSleep(otInstance *) { return OT_ERROR_NONE; }

otError otPlatRadioReceive(otInstance *, uint8_t) { return OT_ERROR_NONE; }

otRadioFrame *otPlatRadioGetTransmitBuffer(otInstance *) { return &sTxFrame; }

otError otPlatRadioTransmit(otInstance *, otRadioFrame *)
{
    sTransmitCalls++;
    return OT_ERROR_NONE;
}

otError otPlatRadioEnergyScan(otInstance *, uint8_t, uint16_t) { return OT_ERROR_NONE; }

#if OT_CONFIG_MAC_TARGET_TIME_RX_ENABLE || OT_CONFIG_MAC_TARGET_TIME_TX_ENABLE
otRadioTime64 otPlatRadioGetNow(otInstance *) { return static_cast<uint64_t>(sNowMilli) * 1000ULL; }
#endif

void otPlatAlarmMilliStop(otInstance *) { sAlarmMilliOn = false; }

void otPlatAlarmMilliStartAt(otInstance *, uint32_t aT0, uint32_t aDt)
{
    sAlarmMilliOn = true;
    sAlarmMilliT0 = aT0;
    sAlarmMilliDt = aDt;
}

uint32_t otPlatAlarmMilliGetNow(void) { return sNowMilli; }

} // extern "C"

static void ResetState(otRadioCaps aCaps)
{
    sRadioCaps     = aCaps;
    sEnableCalls   = 0;
    sDisableCalls  = 0;
    sTransmitCalls = 0;

    ClearAllBytes(sTxPsdu);
    ClearAllBytes(sTxFrame);
    sTxFrame.mPsdu = sTxPsdu;

    sAlarmMilliOn = false;
    sAlarmMilliT0 = 0;
    sAlarmMilliDt = 0;
    sNowMilli     = 1000;

    sLinkRawRxDoneCount1        = 0;
    sLinkRawRxDoneCount2        = 0;
    sLinkRawTxDoneCount         = 0;
    sLinkRawEnergyScanDoneCount = 0;
    sActiveScanDoneCount        = 0;
    sEnergyScanDoneCount        = 0;
    sEnableLinkRawInScanDone    = false;
    sEnableLinkRawInScanError   = OT_ERROR_FAILED;
    sScanDoneCallback           = nullptr;
}

static void FireAlarmMilli(Instance &aInstance)
{
    VerifyOrQuit(sAlarmMilliOn);
    sNowMilli     = sAlarmMilliT0 + sAlarmMilliDt;
    sAlarmMilliOn = false;
    otPlatAlarmMilliFired(&aInstance);
    otTaskletsProcess(&aInstance);
}

static void PrepareDummyTxFrame(Mac::SubMac &aSubMac)
{
    Mac::TxFrame &frame = aSubMac.GetTransmitFrame();

    frame.SetChannel(kChannel);
    frame.SetLength(5);
    frame.SetCsmaCaEnabled(true);
    frame.SetMaxCsmaBackoffs(2);
    frame.SetMaxFrameRetries(0);
    frame.SetIsSecurityProcessed(true);
}

static void HandleLinkRawReceiveDone1(otInstance *, otRadioFrame *, otError) { sLinkRawRxDoneCount1++; }
static void HandleLinkRawReceiveDone2(otInstance *, otRadioFrame *, otError) { sLinkRawRxDoneCount2++; }
static void HandleLinkRawTransmitDone(otInstance *, otRadioFrame *, otRadioFrame *, otError) { sLinkRawTxDoneCount++; }
static void HandleLinkRawEnergyScanDone(otInstance *, int8_t) { sLinkRawEnergyScanDoneCount++; }

static void HandleActiveScanResult(otActiveScanResult *aResult, void *aContext)
{
    Instance *instance = static_cast<Instance *>(aContext);

    VerifyOrQuit(aResult == nullptr);
    sActiveScanDoneCount++;

    if (sEnableLinkRawInScanDone)
    {
        sEnableLinkRawInScanDone  = false;
        sEnableLinkRawInScanError = otLinkRawSetReceiveDone(instance, sScanDoneCallback);
    }
}

static void HandleEnergyScanResult(otEnergyScanResult *aResult, void *)
{
    if (aResult == nullptr)
    {
        sEnergyScanDoneCount++;
    }
}

void TestLinkRawEnableDisableAndOps(void)
{
    Instance     *instance;
    Mac::Mac     *mac;
    Mac::SubMac  *subMac;
    Mac::LinkRaw *linkRaw;
    uint8_t       rxPsdu[OT_RADIO_FRAME_MAX_SIZE];
    otRadioFrame  rxFrame;
    uint32_t      enableCalls;
    uint32_t      disableCalls;

    printf("TestLinkRawEnableDisableAndOps()\n");

    ResetState(OT_RADIO_CAPS_ENERGY_SCAN | OT_RADIO_CAPS_ACK_TIMEOUT | OT_RADIO_CAPS_CSMA_BACKOFF);
    instance = testInitInstance();
    mac      = &instance->Get<Mac::Mac>();
    subMac   = &instance->Get<Mac::SubMac>();
    linkRaw  = &instance->Get<Mac::LinkRaw>();

    ClearAllBytes(rxPsdu);
    ClearAllBytes(rxFrame);
    rxFrame.mPsdu   = rxPsdu;
    rxFrame.mLength = 5;

    VerifyOrQuit(mac->IsEnabled());
    VerifyOrQuit(!linkRaw->IsEnabled());

    // Idempotent disable when already disabled.
    SuccessOrQuit(otLinkRawSetReceiveDone(instance, nullptr));
    VerifyOrQuit(mac->IsEnabled());
    VerifyOrQuit(!linkRaw->IsEnabled());

    // Enabling LinkRaw disables Mac and explicitly enables SubMac.
    SuccessOrQuit(otLinkRawSetReceiveDone(instance, HandleLinkRawReceiveDone1));
    VerifyOrQuit(linkRaw->IsEnabled());
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);

    // otLinkSetEnabled() is rejected while LinkRaw is enabled.
    VerifyOrQuit(otLinkSetEnabled(instance, true) == OT_ERROR_INVALID_STATE);
    VerifyOrQuit(otLinkSetEnabled(instance, false) == OT_ERROR_INVALID_STATE);
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(linkRaw->IsEnabled());

    // Receive() succeeds and routes frames to LinkRaw.
    SuccessOrQuit(otLinkRawReceive(instance));
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateReceive);
    otPlatRadioReceiveDone(instance, &rxFrame, OT_ERROR_NONE);
    VerifyOrQuit(sLinkRawRxDoneCount1 == 1);
    VerifyOrQuit(sLinkRawRxDoneCount2 == 0);

    // Swapping callback while enabled updates callback without cycling SubMac.
    enableCalls  = sEnableCalls;
    disableCalls = sDisableCalls;
    SuccessOrQuit(otLinkRawSetReceiveDone(instance, HandleLinkRawReceiveDone2));
    VerifyOrQuit(sEnableCalls == enableCalls);
    VerifyOrQuit(sDisableCalls == disableCalls);
    VerifyOrQuit(!mac->IsEnabled());
    otPlatRadioReceiveDone(instance, &rxFrame, OT_ERROR_NONE);
    VerifyOrQuit(sLinkRawRxDoneCount1 == 1);
    VerifyOrQuit(sLinkRawRxDoneCount2 == 1);

    // Transmit() succeeds; disabling LinkRaw while transmitting returns kErrorBusy.
    PrepareDummyTxFrame(*subMac);
    SuccessOrQuit(otLinkRawTransmit(instance, HandleLinkRawTransmitDone));
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateTransmit);
    VerifyOrQuit(otLinkRawSetReceiveDone(instance, nullptr) == OT_ERROR_BUSY);
    VerifyOrQuit(linkRaw->IsEnabled());
    otPlatRadioTxDone(instance, &sTxFrame, nullptr, OT_ERROR_NONE);
    VerifyOrQuit(sLinkRawTxDoneCount == 1);

    // EnergyScan() succeeds; disabling LinkRaw while scanning returns kErrorBusy.
    SuccessOrQuit(otLinkRawEnergyScan(instance, kChannel, kScanDuration, HandleLinkRawEnergyScanDone));
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateEnergyScan);
    VerifyOrQuit(otLinkRawSetReceiveDone(instance, nullptr) == OT_ERROR_BUSY);
    VerifyOrQuit(linkRaw->IsEnabled());
    otPlatRadioEnergyScanDone(instance, kScanRssi);
    VerifyOrQuit(sLinkRawEnergyScanDoneCount == 1);

    // Disabling LinkRaw disables SubMac and restores Mac.
    SuccessOrQuit(otLinkRawSetReceiveDone(instance, nullptr));
    VerifyOrQuit(!linkRaw->IsEnabled());
    VerifyOrQuit(mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) != UnitTester::kStateDisabled);

    // When Mac was disabled before enabling LinkRaw, disabling LinkRaw keeps Mac disabled.
    SuccessOrQuit(otLinkSetEnabled(instance, false));
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateDisabled);

    SuccessOrQuit(otLinkRawSetReceiveDone(instance, nullptr));
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateDisabled);

    SuccessOrQuit(otLinkRawSetReceiveDone(instance, HandleLinkRawReceiveDone1));
    VerifyOrQuit(linkRaw->IsEnabled());
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);

    SuccessOrQuit(otLinkRawSetReceiveDone(instance, nullptr));
    VerifyOrQuit(!linkRaw->IsEnabled());
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateDisabled);

    testFreeInstance(instance);
}

void TestLinkRawBusyDuringMacOperations(void)
{
    Instance     *instance;
    Mac::Mac     *mac;
    Mac::SubMac  *subMac;
    Mac::LinkRaw *linkRaw;

    printf("TestLinkRawBusyDuringMacOperations()\n");

    ResetState(OT_RADIO_CAPS_ENERGY_SCAN | OT_RADIO_CAPS_ACK_TIMEOUT | OT_RADIO_CAPS_CSMA_BACKOFF);
    instance = testInitInstance();
    mac      = &instance->Get<Mac::Mac>();
    subMac   = &instance->Get<Mac::SubMac>();
    linkRaw  = &instance->Get<Mac::LinkRaw>();

    // Pending MAC operation rejects enable with kErrorBusy, while disable stays idempotent.
    SuccessOrQuit(otLinkActiveScan(instance, 1U << kChannel, kScanDuration, HandleActiveScanResult, instance));
    VerifyOrQuit(!mac->IsIdle());
    VerifyOrQuit(otLinkRawSetReceiveDone(instance, HandleLinkRawReceiveDone1) == OT_ERROR_BUSY);
    SuccessOrQuit(otLinkRawSetReceiveDone(instance, nullptr));

    // Active scan during Beacon Request TX rejects enable with kErrorBusy.
    otTaskletsProcess(instance);
    VerifyOrQuit(mac->IsActiveScanInProgress());
    VerifyOrQuit(subMac->IsTransmittingOrScanning());
    VerifyOrQuit(otLinkRawSetReceiveDone(instance, HandleLinkRawReceiveDone1) == OT_ERROR_BUSY);

    // Active scan during scan-duration timer wait rejects enable with kErrorBusy.
    otPlatRadioTxDone(instance, &sTxFrame, nullptr, OT_ERROR_NONE);
    VerifyOrQuit(mac->IsActiveScanInProgress());
    VerifyOrQuit(!subMac->IsTransmittingOrScanning());
    VerifyOrQuit(otLinkRawSetReceiveDone(instance, HandleLinkRawReceiveDone1) == OT_ERROR_BUSY);

    FireAlarmMilli(*instance);
    VerifyOrQuit(sActiveScanDoneCount == 1);
    VerifyOrQuit(!mac->IsActiveScanInProgress());
    VerifyOrQuit(mac->IsIdle());

    // Energy scan and deferred MAC disable both reject enable with kErrorBusy without losing callback.
    SuccessOrQuit(otLinkEnergyScan(instance, 1U << kChannel, kScanDuration, HandleEnergyScanResult, instance));
    otTaskletsProcess(instance);
    VerifyOrQuit(mac->IsEnergyScanInProgress());
    VerifyOrQuit(otLinkRawSetReceiveDone(instance, HandleLinkRawReceiveDone1) == OT_ERROR_BUSY);

    mac->SetEnabled(false);
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(mac->IsEnergyScanInProgress());
    VerifyOrQuit(otLinkRawSetReceiveDone(instance, HandleLinkRawReceiveDone1) == OT_ERROR_BUSY);

    otPlatRadioEnergyScanDone(instance, kScanRssi);
    VerifyOrQuit(sEnergyScanDoneCount == 1);
    VerifyOrQuit(!mac->IsEnergyScanInProgress());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateDisabled);

    // Frame TX rejects enable with kErrorBusy.
    {
        uint32_t txCalls = sTransmitCalls;

        mac->SetEnabled(true);
        SuccessOrQuit(otIp6SetEnabled(instance, true));
        SuccessOrQuit(otThreadSetEnabled(instance, true));
        otTaskletsProcess(instance);

        for (uint32_t i = 0; (sTransmitCalls == txCalls) && sAlarmMilliOn && (i < 10); i++)
        {
            FireAlarmMilli(*instance);
        }

        VerifyOrQuit(sTransmitCalls > txCalls);
        VerifyOrQuit(mac->IsInTransmitState());
    }

    SuccessOrQuit(otThreadSetEnabled(instance, false));
    SuccessOrQuit(otIp6SetEnabled(instance, false));
    VerifyOrQuit(mac->IsInTransmitState());
    VerifyOrQuit(otLinkRawSetReceiveDone(instance, HandleLinkRawReceiveDone1) == OT_ERROR_BUSY);
    VerifyOrQuit(!linkRaw->IsEnabled());

    otPlatRadioTxDone(instance, &sTxFrame, nullptr, OT_ERROR_NONE);
    VerifyOrQuit(!mac->IsInTransmitState());
    VerifyOrQuit(mac->IsIdle());

    testFreeInstance(instance);
}

void TestLinkRawEnableInCallbackAndWithPostedOperationTask(void)
{
    Instance     *instance;
    Mac::Mac     *mac;
    Mac::SubMac  *subMac;
    Mac::LinkRaw *linkRaw;

    printf("TestLinkRawEnableInCallbackAndWithPostedOperationTask()\n");

    ResetState(OT_RADIO_CAPS_ENERGY_SCAN | OT_RADIO_CAPS_ACK_TIMEOUT | OT_RADIO_CAPS_CSMA_BACKOFF);
    instance = testInitInstance();
    mac      = &instance->Get<Mac::Mac>();
    subMac   = &instance->Get<Mac::SubMac>();
    linkRaw  = &instance->Get<Mac::LinkRaw>();

    // Enabling LinkRaw inside an active scan completion callback keeps SubMac enabled.
    sEnableLinkRawInScanDone = true;
    sScanDoneCallback        = HandleLinkRawReceiveDone1;
    SuccessOrQuit(otLinkActiveScan(instance, 1U << kChannel, kScanDuration, HandleActiveScanResult, instance));
    otTaskletsProcess(instance);
    otPlatRadioTxDone(instance, &sTxFrame, nullptr, OT_ERROR_NONE);
    FireAlarmMilli(*instance);

    VerifyOrQuit(sActiveScanDoneCount == 1);
    SuccessOrQuit(sEnableLinkRawInScanError);
    VerifyOrQuit(linkRaw->IsEnabled());
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);

    SuccessOrQuit(otLinkRawSetReceiveDone(instance, nullptr));
    VerifyOrQuit(!linkRaw->IsEnabled());
    VerifyOrQuit(mac->IsEnabled());

    // Enabling LinkRaw inside a scan completion callback after deferred MAC disable keeps SubMac enabled
    // and leaves Mac disabled once LinkRaw is later disabled.
    sActiveScanDoneCount      = 0;
    sEnableLinkRawInScanDone  = true;
    sEnableLinkRawInScanError = OT_ERROR_FAILED;
    SuccessOrQuit(otLinkActiveScan(instance, 1U << kChannel, kScanDuration, HandleActiveScanResult, instance));
    otTaskletsProcess(instance);
    mac->SetEnabled(false);
    otPlatRadioTxDone(instance, &sTxFrame, nullptr, OT_ERROR_NONE);

    VerifyOrQuit(sActiveScanDoneCount == 1);
    SuccessOrQuit(sEnableLinkRawInScanError);
    VerifyOrQuit(linkRaw->IsEnabled());
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);

    SuccessOrQuit(otLinkRawSetReceiveDone(instance, nullptr));
    VerifyOrQuit(!linkRaw->IsEnabled());
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateDisabled);

    // Previously posted `mOperationTask` running after LinkRaw was enabled must not disable SubMac.
    mac->SetEnabled(true);
    SuccessOrQuit(otLinkActiveScan(instance, 1U << kChannel, kScanDuration, HandleActiveScanResult, instance));
    SuccessOrQuit(otLinkSetEnabled(instance, false));
    VerifyOrQuit(mac->IsIdle());
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateDisabled);

    SuccessOrQuit(otLinkRawSetReceiveDone(instance, HandleLinkRawReceiveDone1));
    VerifyOrQuit(linkRaw->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);

    otTaskletsProcess(instance);
    VerifyOrQuit(linkRaw->IsEnabled());
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateSleep);

    SuccessOrQuit(otLinkRawSetReceiveDone(instance, nullptr));
    VerifyOrQuit(!linkRaw->IsEnabled());
    VerifyOrQuit(!mac->IsEnabled());
    VerifyOrQuit(UnitTester::GetState(*subMac) == UnitTester::kStateDisabled);

    testFreeInstance(instance);
}

#endif // OPENTHREAD_CONFIG_LINK_RAW_ENABLE

} // namespace ot

int main(void)
{
#if OPENTHREAD_CONFIG_LINK_RAW_ENABLE
    ot::TestLinkRawEnableDisableAndOps();
    ot::TestLinkRawBusyDuringMacOperations();
    ot::TestLinkRawEnableInCallbackAndWithPostedOperationTask();
#endif

    printf("All tests passed!\n");
    return 0;
}
