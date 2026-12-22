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

#include <stdio.h>

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

static constexpr uint8_t  kChannel            = 20;
static constexpr uint32_t kScanChannelMask    = (1U << 11) | (1U << 12);
static constexpr uint16_t kEnergyScanDuration = 200;
static constexpr uint16_t kLongScanDuration   = 5000;
static constexpr int8_t   kLateEnergyScanRssi = -50;
static constexpr uint32_t kWaitStepUs         = 50;
static constexpr uint32_t kMaxWaitSteps       = 40000; // 2 seconds of `kWaitStepUs` steps.

struct ScanContext
{
    void Clear(void)
    {
        mActiveScanDone = false;
        mEnergyScanDone = false;
    }

    bool mActiveScanDone;
    bool mEnergyScanDone;
};

void HandleActiveScanResult(otActiveScanResult *aResult, void *aContext)
{
    if (aResult == nullptr)
    {
        static_cast<ScanContext *>(aContext)->mActiveScanDone = true;
    }
}

void HandleEnergyScanResult(otEnergyScanResult *aResult, void *aContext)
{
    if (aResult == nullptr)
    {
        static_cast<ScanContext *>(aContext)->mEnergyScanDone = true;
    }
}

bool IsRadioEnabled(Node &aNode) { return aNode.mRadio.mState != Radio::kStateDisabled; }

struct DisableOnTxContext
{
    Node *mNode;
    bool  mDisabled;
    bool  mWasInTransmitState;
    bool  mRadioEnabledAfterDisable;
};

void HandlePcapDisableMacOnTx(const otRadioFrame *aFrame, bool aIsTx, void *aContext)
{
    // Disables the MAC when a frame tx starts, i.e., while the
    // MAC transmit operation is ongoing.

    DisableOnTxContext &context = *static_cast<DisableOnTxContext *>(aContext);
    Mac::Mac           &mac     = context.mNode->Get<Mac::Mac>();

    OT_UNUSED_VARIABLE(aFrame);

    VerifyOrExit(aIsTx && !context.mDisabled);

    context.mWasInTransmitState = mac.IsInTransmitState();
    mac.SetEnabled(false);
    context.mDisabled                 = true;
    context.mRadioEnabledAfterDisable = IsRadioEnabled(*context.mNode);

exit:
    return;
}

void TestMacDisableWhileIdle(void)
{
    Core         nexus;
    Node        &node   = nexus.CreateNode();
    Mac::Mac    &mac    = node.Get<Mac::Mac>();
    Mac::SubMac &subMac = node.Get<Mac::SubMac>();

    Log("------------------------------------------------------------------------------------------------------");
    Log("TestMacDisableWhileIdle");

    nexus.AdvanceTime(0);

    VerifyOrQuit(mac.IsEnabled());
    VerifyOrQuit(IsRadioEnabled(node));

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Disable MAC while idle");

    mac.SetEnabled(false);

    VerifyOrQuit(!mac.IsEnabled());
    VerifyOrQuit(!IsRadioEnabled(node));

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Update idle mode while MAC is disabled");

    SuccessOrQuit(mac.SetPanChannel(kChannel));
    mac.SetRxOnWhenIdle(true);
    mac.SetPromiscuous(true);
    mac.SetPromiscuous(false);
    mac.SetRadioFilterEnabled(true);
    mac.SetRadioFilterEnabled(false);

    nexus.AdvanceTime(Time::kOneSecondInMsec);

    VerifyOrQuit(!mac.IsEnabled());
    VerifyOrQuit(!IsRadioEnabled(node));

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Check SubMac Sleep() and Disable() while disabled");

    VerifyOrQuit(subMac.Sleep() == kErrorInvalidState);
    SuccessOrQuit(subMac.Disable());
    VerifyOrQuit(!IsRadioEnabled(node));

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Report a late energy scan done from the radio while disabled");

    otPlatRadioEnergyScanDone(&node.GetInstance(), kLateEnergyScanRssi);
    VerifyOrQuit(!subMac.IsTransmittingOrScanning());
    VerifyOrQuit(!IsRadioEnabled(node));

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Re-enable MAC and check the idle mode is applied");

    mac.SetEnabled(true);

    VerifyOrQuit(mac.IsEnabled());
    VerifyOrQuit(node.mRadio.mState == Radio::kStateReceive);
    VerifyOrQuit(node.mRadio.mChannel == kChannel);

    mac.SetRxOnWhenIdle(false);
    VerifyOrQuit(node.mRadio.mState == Radio::kStateSleep);

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Form network after re-enable");

    node.Form();
    nexus.AdvanceTime(13 * Time::kOneSecondInMsec);

    VerifyOrQuit(node.Get<Mle::Mle>().IsLeader());
}

void TestMacDisableDuringActiveScan(void)
{
    Core         nexus;
    Node        &node   = nexus.CreateNode();
    Mac::Mac    &mac    = node.Get<Mac::Mac>();
    Mac::SubMac &subMac = node.Get<Mac::SubMac>();
    ScanContext  context;

    Log("------------------------------------------------------------------------------------------------------");
    Log("TestMacDisableDuringActiveScan");

    nexus.AdvanceTime(0);

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Disable MAC while the Beacon Request tx of an active scan is ongoing");

    context.Clear();
    SuccessOrQuit(mac.ActiveScan(kScanChannelMask, 0, HandleActiveScanResult, &context));
    nexus.AdvanceTime(0);

    VerifyOrQuit(mac.IsActiveScanInProgress());
    VerifyOrQuit(subMac.IsTransmittingOrScanning());

    mac.SetEnabled(false);

    VerifyOrQuit(!mac.IsEnabled());
    VerifyOrQuit(IsRadioEnabled(node));

    nexus.AdvanceTime(Time::kOneSecondInMsec);

    VerifyOrQuit(context.mActiveScanDone);
    VerifyOrQuit(!mac.IsActiveScanInProgress());
    VerifyOrQuit(!IsRadioEnabled(node));

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Re-enable MAC and perform a new active scan");

    mac.SetEnabled(true);
    VerifyOrQuit(IsRadioEnabled(node));

    context.Clear();
    SuccessOrQuit(mac.ActiveScan(kScanChannelMask, 0, HandleActiveScanResult, &context));
    nexus.AdvanceTime(5 * Time::kOneSecondInMsec);

    VerifyOrQuit(context.mActiveScanDone);
    VerifyOrQuit(IsRadioEnabled(node));
}

void TestMacReenableDuringActiveScan(void)
{
    Core         nexus;
    Node        &node   = nexus.CreateNode();
    Mac::Mac    &mac    = node.Get<Mac::Mac>();
    Mac::SubMac &subMac = node.Get<Mac::SubMac>();
    ScanContext  context;

    Log("------------------------------------------------------------------------------------------------------");
    Log("TestMacReenableDuringActiveScan");

    nexus.AdvanceTime(0);

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Disable and re-enable MAC before the ongoing active scan finishes");

    context.Clear();
    SuccessOrQuit(mac.ActiveScan(kScanChannelMask, 0, HandleActiveScanResult, &context));
    nexus.AdvanceTime(0);

    VerifyOrQuit(subMac.IsTransmittingOrScanning());

    mac.SetEnabled(false);
    mac.SetEnabled(true);

    VerifyOrQuit(mac.IsEnabled());
    VerifyOrQuit(mac.IsActiveScanInProgress());
    VerifyOrQuit(IsRadioEnabled(node));

    nexus.AdvanceTime(5 * Time::kOneSecondInMsec);

    VerifyOrQuit(context.mActiveScanDone);
    VerifyOrQuit(!mac.IsActiveScanInProgress());
    VerifyOrQuit(IsRadioEnabled(node));

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Disable MAC while idle");

    mac.SetEnabled(false);
    VerifyOrQuit(!IsRadioEnabled(node));
}

void TestMacDisableWhileActiveScanWaits(void)
{
    Core         nexus;
    Node        &node   = nexus.CreateNode();
    Mac::Mac    &mac    = node.Get<Mac::Mac>();
    Mac::SubMac &subMac = node.Get<Mac::SubMac>();
    ScanContext  context;
    uint32_t     steps;

    Log("------------------------------------------------------------------------------------------------------");
    Log("TestMacDisableWhileActiveScanWaits");

    nexus.AdvanceTime(0);

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Disable MAC while an active scan waits for the scan duration after its Beacon Request tx");

    context.Clear();
    SuccessOrQuit(mac.ActiveScan(kScanChannelMask, kLongScanDuration, HandleActiveScanResult, &context));
    nexus.AdvanceTime(0);

    for (steps = 0; subMac.IsTransmittingOrScanning(); steps++)
    {
        VerifyOrQuit(steps < kMaxWaitSteps);
        nexus.AdvanceTimeUs(kWaitStepUs);
    }

    VerifyOrQuit(mac.IsActiveScanInProgress());

    mac.SetEnabled(false);

    VerifyOrQuit(!mac.IsEnabled());
    VerifyOrQuit(!context.mActiveScanDone);

    nexus.AdvanceTime(1);

    VerifyOrQuit(context.mActiveScanDone);
    VerifyOrQuit(!mac.IsActiveScanInProgress());
    VerifyOrQuit(!IsRadioEnabled(node));
}

void TestMacDisableDuringEnergyScan(void)
{
    Core         nexus;
    Node        &node   = nexus.CreateNode();
    Mac::Mac    &mac    = node.Get<Mac::Mac>();
    Mac::SubMac &subMac = node.Get<Mac::SubMac>();
    ScanContext  context;

    Log("------------------------------------------------------------------------------------------------------");
    Log("TestMacDisableDuringEnergyScan");

    nexus.AdvanceTime(0);

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Disable MAC while an energy scan is ongoing");

    context.Clear();
    SuccessOrQuit(mac.EnergyScan(kScanChannelMask, kEnergyScanDuration, HandleEnergyScanResult, &context));
    nexus.AdvanceTime(0);

    VerifyOrQuit(mac.IsEnergyScanInProgress());
    VerifyOrQuit(subMac.IsTransmittingOrScanning());

    mac.SetEnabled(false);

    VerifyOrQuit(!mac.IsEnabled());
    VerifyOrQuit(IsRadioEnabled(node));

    nexus.AdvanceTime(Time::kOneSecondInMsec);

    VerifyOrQuit(context.mEnergyScanDone);
    VerifyOrQuit(!mac.IsEnergyScanInProgress());
    VerifyOrQuit(!IsRadioEnabled(node));

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Re-enable MAC and perform a new energy scan");

    mac.SetEnabled(true);
    VerifyOrQuit(IsRadioEnabled(node));

    context.Clear();
    SuccessOrQuit(mac.EnergyScan(kScanChannelMask, kEnergyScanDuration, HandleEnergyScanResult, &context));
    nexus.AdvanceTime(Time::kOneSecondInMsec);

    VerifyOrQuit(context.mEnergyScanDone);
    VerifyOrQuit(IsRadioEnabled(node));
}

void TestMacDisableDuringDirectTx(void)
{
    Core               nexus;
    Node              &leader = nexus.CreateNode();
    Node              &child  = nexus.CreateNode();
    Mac::Mac          &mac    = leader.Get<Mac::Mac>();
    DisableOnTxContext context;
    uint32_t           txTotal;

    Log("------------------------------------------------------------------------------------------------------");
    Log("TestMacDisableDuringDirectTx");

    nexus.AdvanceTime(0);

    leader.Form();
    nexus.AdvanceTime(13 * Time::kOneSecondInMsec);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    child.Join(leader, Node::kAsMed);
    nexus.AdvanceTime(10 * Time::kOneSecondInMsec);
    VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Disable MAC while a direct frame tx is ongoing");

    context.mNode     = &leader;
    context.mDisabled = false;
    leader.Get<Mac::SubMac>().SetPcapCallback(HandlePcapDisableMacOnTx, &context);

    leader.SendEchoRequest(child.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.AdvanceTime(Time::kOneSecondInMsec);

    leader.Get<Mac::SubMac>().SetPcapCallback(nullptr, nullptr);

    VerifyOrQuit(context.mDisabled);
    VerifyOrQuit(context.mWasInTransmitState);
    VerifyOrQuit(context.mRadioEnabledAfterDisable);
    VerifyOrQuit(!mac.IsEnabled());

    VerifyOrQuit(!mac.IsInTransmitState());
    VerifyOrQuit(!IsRadioEnabled(leader));

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Re-enable MAC and send a new frame");

    mac.SetEnabled(true);
    VerifyOrQuit(IsRadioEnabled(leader));

    txTotal = mac.GetCounters().mTxTotal;
    leader.SendEchoRequest(child.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.AdvanceTime(Time::kOneSecondInMsec);

    VerifyOrQuit(mac.GetCounters().mTxTotal > txTotal);
}

void TestMacDisableWhileWaitingForData(void)
{
    Core      nexus;
    Node     &leader = nexus.CreateNode();
    Node     &sed    = nexus.CreateNode();
    Mac::Mac &mac    = sed.Get<Mac::Mac>();
    uint32_t  txDataPoll;
    uint32_t  steps;

    Log("------------------------------------------------------------------------------------------------------");
    Log("TestMacDisableWhileWaitingForData");

    nexus.AdvanceTime(0);

    leader.Form();
    nexus.AdvanceTime(13 * Time::kOneSecondInMsec);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    sed.Join(leader, Node::kAsSed);
    nexus.AdvanceTime(10 * Time::kOneSecondInMsec);
    VerifyOrQuit(sed.Get<Mle::Mle>().IsChild());

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Disable MAC while waiting for data after a poll ack with frame pending");

    // The leader acks the data poll with frame pending set but has no
    // frame to send, so the SED keeps waiting for data.

    SuccessOrQuit(leader.Get<ot::Radio::Radio>().AddSrcMatchShortEntry(sed.Get<Mle::Mle>().GetRloc16()));
    SuccessOrQuit(sed.Get<DataPollSender>().SendDataPoll());

    for (steps = 0; mac.IsInTransmitState() || (sed.mRadio.mState != Radio::kStateReceive); steps++)
    {
        VerifyOrQuit(steps < kMaxWaitSteps);
        nexus.AdvanceTimeUs(kWaitStepUs);
    }

    mac.SetEnabled(false);

    VerifyOrQuit(!mac.IsEnabled());
    VerifyOrQuit(!IsRadioEnabled(sed));

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Re-enable MAC and send a new data poll");

    mac.SetEnabled(true);
    VerifyOrQuit(IsRadioEnabled(sed));

    txDataPoll = mac.GetCounters().mTxDataPoll;
    SuccessOrQuit(sed.Get<DataPollSender>().SendDataPoll());
    nexus.AdvanceTime(Time::kOneSecondInMsec);

    VerifyOrQuit(mac.GetCounters().mTxDataPoll > txDataPoll);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestMacDisableWhileIdle();
    ot::Nexus::TestMacDisableDuringActiveScan();
    ot::Nexus::TestMacReenableDuringActiveScan();
    ot::Nexus::TestMacDisableWhileActiveScanWaits();
    ot::Nexus::TestMacDisableDuringEnergyScan();
    ot::Nexus::TestMacDisableDuringDirectTx();
    ot::Nexus::TestMacDisableWhileWaitingForData();

    printf("All tests passed\n");
    return 0;
}
