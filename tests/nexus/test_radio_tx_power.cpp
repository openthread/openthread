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

#include <openthread/platform/radio.h>

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "platform/nexus_radio_model.hpp"
#include "thread/link_metrics.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormNetworkTime = 13 * 1000;
static constexpr uint32_t kAttachTime      = 20 * 1000;
static constexpr uint32_t kLinkMetricsTime = 5 * 1000;

struct LinkMetricsContext
{
    bool                mMgmtReceived;
    otLinkMetricsStatus mMgmtStatus;
    bool                mEnhAckReceived;
    otLinkMetricsValues mEnhAckValues;

    void Reset(void)
    {
        mMgmtReceived   = false;
        mMgmtStatus     = OT_LINK_METRICS_STATUS_OTHER_ERROR;
        mEnhAckReceived = false;
        ClearAllBytes(mEnhAckValues);
    }
};

static void HandleMgmtResponse(const otIp6Address *aAddress, otLinkMetricsStatus aStatus, void *aContext)
{
    OT_UNUSED_VARIABLE(aAddress);

    LinkMetricsContext *context = static_cast<LinkMetricsContext *>(aContext);

    context->mMgmtReceived = true;
    context->mMgmtStatus   = aStatus;
}

static void HandleEnhAckProbingReport(otShortAddress             aShortAddress,
                                      const otExtAddress        *aExtAddress,
                                      const otLinkMetricsValues *aMetricsValues,
                                      void                      *aContext)
{
    OT_UNUSED_VARIABLE(aShortAddress);
    OT_UNUSED_VARIABLE(aExtAddress);

    LinkMetricsContext *context = static_cast<LinkMetricsContext *>(aContext);

    context->mEnhAckReceived = true;
    context->mEnhAckValues   = *aMetricsValues;
}

void TestRadioConfigApis(void)
{
    Core   nexus;
    Node  &node1     = nexus.CreateNode();
    Node  &node2     = nexus.CreateNode();
    int8_t txPower   = 0;
    int8_t threshold = 0;

    Log("---------------------------------------------------------------------------------------");
    Log("TestRadioConfigApis");

    SuccessOrQuit(otPlatRadioGetTransmitPower(&node1.GetInstance(), &txPower));
    VerifyOrQuit(txPower == Radio::kDefaultTxPower);

    SuccessOrQuit(otPlatRadioGetCcaEnergyDetectThreshold(&node1.GetInstance(), &threshold));
    VerifyOrQuit(threshold == Radio::kDefaultCcaEnergyDetectThreshold);

    VerifyOrQuit(otPlatRadioGetTransmitPower(&node1.GetInstance(), nullptr) == kErrorInvalidArgs);
    VerifyOrQuit(otPlatRadioGetCcaEnergyDetectThreshold(&node1.GetInstance(), nullptr) == kErrorInvalidArgs);

    SuccessOrQuit(otPlatRadioSetTransmitPower(&node1.GetInstance(), -15));
    SuccessOrQuit(otPlatRadioSetCcaEnergyDetectThreshold(&node1.GetInstance(), -62));

    SuccessOrQuit(otPlatRadioGetTransmitPower(&node1.GetInstance(), &txPower));
    VerifyOrQuit(txPower == -15);
    SuccessOrQuit(otPlatRadioGetCcaEnergyDetectThreshold(&node1.GetInstance(), &threshold));
    VerifyOrQuit(threshold == -62);

    SuccessOrQuit(otPlatRadioGetTransmitPower(&node2.GetInstance(), &txPower));
    VerifyOrQuit(txPower == Radio::kDefaultTxPower);
    SuccessOrQuit(otPlatRadioGetCcaEnergyDetectThreshold(&node2.GetInstance(), &threshold));
    VerifyOrQuit(threshold == Radio::kDefaultCcaEnergyDetectThreshold);

    node1.InputCli("txpower");
    VerifyOrQuit(node1.IsCliOutputSuccess());
    VerifyOrQuit(node1.GetCliOutputLines()[0].Matches("-15 dBm"));

    node1.InputCli("txpower 6");
    VerifyOrQuit(node1.IsCliOutputSuccess());
    SuccessOrQuit(otPlatRadioGetTransmitPower(&node1.GetInstance(), &txPower));
    VerifyOrQuit(txPower == 6);

    node1.InputCli("ccathreshold");
    VerifyOrQuit(node1.IsCliOutputSuccess());
    VerifyOrQuit(node1.GetCliOutputLines()[0].Matches("-62 dBm"));

    node1.InputCli("ccathreshold -80");
    VerifyOrQuit(node1.IsCliOutputSuccess());
    SuccessOrQuit(otPlatRadioGetCcaEnergyDetectThreshold(&node1.GetInstance(), &threshold));
    VerifyOrQuit(threshold == -80);

    node1.mRadio.Reset();

    SuccessOrQuit(otPlatRadioGetTransmitPower(&node1.GetInstance(), &txPower));
    VerifyOrQuit(txPower == Radio::kDefaultTxPower);
    SuccessOrQuit(otPlatRadioGetCcaEnergyDetectThreshold(&node1.GetInstance(), &threshold));
    VerifyOrQuit(threshold == Radio::kDefaultCcaEnergyDetectThreshold);

    otPlatRadioSetMacFrameCounter(&node1.GetInstance(), 100);
    VerifyOrQuit(node1.mRadio.mRadioContext.mMacFrameCounter == 100);
    VerifyOrQuit(!node1.mRadio.mMacFrameCounterReset);

    otPlatRadioSetMacFrameCounterIfLarger(&node1.GetInstance(), 50);
    VerifyOrQuit(node1.mRadio.mRadioContext.mMacFrameCounter == 100);

    otPlatRadioSetMacFrameCounterIfLarger(&node1.GetInstance(), 100);
    VerifyOrQuit(node1.mRadio.mRadioContext.mMacFrameCounter == 100);

    otPlatRadioSetMacFrameCounterIfLarger(&node1.GetInstance(), 200);
    VerifyOrQuit(node1.mRadio.mRadioContext.mMacFrameCounter == 200);

    otPlatRadioSetMacFrameCounter(&node1.GetInstance(), 0);
    VerifyOrQuit(node1.mRadio.mMacFrameCounterReset);

    otPlatRadioSetMacFrameCounterIfLarger(&node1.GetInstance(), 10);
    VerifyOrQuit(node1.mRadio.mRadioContext.mMacFrameCounter == 10);
    VerifyOrQuit(!node1.mRadio.mMacFrameCounterReset);
}

void TestTxPowerPacketDelivery(void)
{
    Core         nexus;
    Node        &leader = nexus.CreateNode();
    Node        &fed    = nexus.CreateNode();
    Ip6::Address leaderMleid;
    Ip6::Address fedMleid;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTxPowerPacketDelivery");

    leader.SetName("LEADER");
    fed.SetName("FED");

    leader.SetPosition(0.0f, 0.0f);
    fed.SetPosition(100.0f, 0.0f);

    VerifyOrQuit(RadioModel::CalculateRssi(leader, fed) == -80);
    VerifyOrQuit(RadioModel::CalculateRssi(fed, leader) == -80);

    nexus.AdvanceTime(0);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    fed.Join(leader, Node::kAsFed);
    nexus.AdvanceTime(kAttachTime);
    VerifyOrQuit(fed.Get<Mle::Mle>().IsChild());

    leaderMleid = leader.Get<Mle::Mle>().GetMeshLocalEid();
    fedMleid    = fed.Get<Mle::Mle>().GetMeshLocalEid();

    nexus.SendAndVerifyEchoRequest(fed, leaderMleid);
    nexus.SendAndVerifyEchoRequest(leader, fedMleid);

    SuccessOrQuit(otPlatRadioSetTransmitPower(&fed.GetInstance(), -25));
    VerifyOrQuit(RadioModel::CalculateRssi(fed, leader) == -105);
    VerifyOrQuit(RadioModel::ShouldDropPacket(RadioModel::CalculateRssi(fed, leader)));
    VerifyOrQuit(RadioModel::CalculateRssi(leader, fed) == -80);
    VerifyOrQuit(!RadioModel::ShouldDropPacket(RadioModel::CalculateRssi(leader, fed)));

    nexus.SendAndVerifyNoEchoResponse(fed, leaderMleid);
    nexus.SendAndVerifyNoEchoResponse(leader, fedMleid);

    SuccessOrQuit(otPlatRadioSetTransmitPower(&fed.GetInstance(), 5));
    VerifyOrQuit(RadioModel::CalculateRssi(fed, leader) == -75);
    VerifyOrQuit(!RadioModel::ShouldDropPacket(RadioModel::CalculateRssi(fed, leader)));

    nexus.SendAndVerifyEchoRequest(fed, leaderMleid);
    nexus.SendAndVerifyEchoRequest(leader, fedMleid);
}

void TestEnhAckProbingRssi(void)
{
    Core                 nexus;
    Node                &leader = nexus.CreateNode();
    Node                &child  = nexus.CreateNode();
    Ip6::Address         leaderLinkLocal;
    LinkMetrics::Metrics metrics;
    LinkMetricsContext   context;

    Log("---------------------------------------------------------------------------------------");
    Log("TestEnhAckProbingRssi");

    leader.SetName("LEADER");
    child.SetName("CHILD");

    leader.SetPosition(0.0f, 0.0f);
    child.SetPosition(10.0f, 0.0f);

    nexus.AdvanceTime(0);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    child.Join(leader, Node::kAsMed);
    nexus.AdvanceTime(kAttachTime);
    VerifyOrQuit(child.Get<Mle::Mle>().IsAttached());

    leaderLinkLocal = leader.Get<ThreadNetif>().GetLinkLocalAddress();

    metrics.Clear();
    metrics.mLinkMargin = true;
    metrics.mRssi       = true;

    context.Reset();
    child.Get<LinkMetrics::Initiator>().SetMgmtResponseCallback(HandleMgmtResponse, &context);
    child.Get<LinkMetrics::Initiator>().SetEnhAckProbingCallback(HandleEnhAckProbingReport, &context);

    SuccessOrQuit(child.Get<LinkMetrics::Initiator>().SendMgmtRequestEnhAckProbing(
        leaderLinkLocal, LinkMetrics::kEnhAckRegister, &metrics));
    nexus.AdvanceTime(kLinkMetricsTime);

    VerifyOrQuit(context.mMgmtReceived);
    VerifyOrQuit(context.mMgmtStatus == OT_LINK_METRICS_STATUS_SUCCESS);

    context.mEnhAckReceived = false;
    nexus.SendAndVerifyEchoRequest(child, leaderLinkLocal);
    VerifyOrQuit(context.mEnhAckReceived);
    VerifyOrQuit(context.mEnhAckValues.mMetrics.mRssi);
    VerifyOrQuit(context.mEnhAckValues.mMetrics.mLinkMargin);
    VerifyOrQuit(context.mEnhAckValues.mRssiValue == -60);
    VerifyOrQuit(context.mEnhAckValues.mLinkMarginValue == 40);

    SuccessOrQuit(otPlatRadioSetTransmitPower(&child.GetInstance(), -15));
    context.mEnhAckReceived = false;
    nexus.SendAndVerifyEchoRequest(child, leaderLinkLocal);
    VerifyOrQuit(context.mEnhAckReceived);
    VerifyOrQuit(context.mEnhAckValues.mRssiValue == -75);
    VerifyOrQuit(context.mEnhAckValues.mLinkMarginValue == 25);

    SuccessOrQuit(otPlatRadioSetTransmitPower(&child.GetInstance(), 0));
    child.SetPosition(100.0f, 0.0f);
    context.mEnhAckReceived = false;
    nexus.SendAndVerifyEchoRequest(child, leaderLinkLocal);
    VerifyOrQuit(context.mEnhAckReceived);
    VerifyOrQuit(context.mEnhAckValues.mRssiValue == -80);
    VerifyOrQuit(context.mEnhAckValues.mLinkMarginValue == 20);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestRadioConfigApis();
    ot::Nexus::TestTxPowerPacketDelivery();
    ot::Nexus::TestEnhAckProbingRssi();
    printf("All tests passed\n");
    return 0;
}
