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
static uint32_t     sTransmitCalls      = 0;
static uint8_t      sTxPsdu[OT_RADIO_FRAME_MAX_SIZE];
static otRadioFrame sTxFrame;

static uint32_t sResultCount     = 0;
static bool     sScanCompleted   = false;
static uint8_t  sLastScanChannel = 0;
static int8_t   sLastScanRssi    = Radio::kInvalidRssi;

extern "C" {

otRadioCaps otPlatRadioGetCaps(otInstance *) { return sRadioCaps; }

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
    VerifyOrQuit(!subMac->IsTransmittingOrScanning());
    VerifyOrQuit(subMac->EnergyScan(kScanChannel, kScanDuration) == kErrorInvalidState);
    otPlatRadioEnergyScanDone(instance, kScanRssi);
    VerifyOrQuit(!subMac->IsTransmittingOrScanning());
    VerifyOrQuit(subMac->EnergyScan(kScanChannel, kScanDuration) == kErrorInvalidState);

    SuccessOrQuit(subMac->Enable());
    SuccessOrQuit(subMac->Sleep());
    otPlatRadioEnergyScanDone(instance, kScanRssi);
    VerifyOrQuit(!subMac->IsTransmittingOrScanning());

    SuccessOrQuit(subMac->Receive(kScanChannel));
    otPlatRadioEnergyScanDone(instance, kScanRssi);
    VerifyOrQuit(!subMac->IsTransmittingOrScanning());

#if OPENTHREAD_CONFIG_MAC_SOFTWARE_CSMA_BACKOFF_ENABLE
    PrepareDummyTxFrame(*subMac);
    SuccessOrQuit(subMac->Send());
    VerifyOrQuit(subMac->IsTransmittingOrScanning());
    VerifyOrQuit(sTransmitCalls == 0);

    otPlatRadioEnergyScanDone(instance, kScanRssi);
    VerifyOrQuit(subMac->IsTransmittingOrScanning());
#endif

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
    VerifyOrQuit(subMac->IsTransmittingOrScanning());

    otPlatRadioEnergyScanDone(instance, kScanRssi);
    VerifyOrQuit(subMac->IsTransmittingOrScanning());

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
    otPlatRadioEnergyScanDone(instance, kScanRssi);
    VerifyOrQuit(!subMac->IsTransmittingOrScanning());
    VerifyOrQuit(sResultCount == 1);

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
    VerifyOrQuit(subMac->EnergyScan(kScanChannel, kScanDuration) == kErrorFailed);
    VerifyOrQuit(sEnergyScanCalls == 1);
    VerifyOrQuit(!subMac->IsTransmittingOrScanning());

    // Subsequent spurious callback must be ignored since state was restored.
    otPlatRadioEnergyScanDone(instance, kScanRssi);
    VerifyOrQuit(!subMac->IsTransmittingOrScanning());

    // A subsequent scan after failure succeeds once the radio stops failing.
    sEnergyScanError = OT_ERROR_NONE;
    SuccessOrQuit(subMac->EnergyScan(kScanChannel, kScanDuration));
    VerifyOrQuit(subMac->IsTransmittingOrScanning());

    testFreeInstance(instance);
}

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
#if OPENTHREAD_CONFIG_MAC_FILTER_ENABLE
    ot::TestRadioFilterEnergyScan();
#endif

    printf("All tests passed!\n");
    return 0;
}
