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

#include "meshcop/dataset_manager.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormNetworkTime    = 13 * 1000;
static constexpr uint32_t kAttachToRouterTime = 200 * 1000;
static constexpr uint32_t kResponseTime       = 10 * 1000;
static constexpr uint32_t kPendingDelayMs     = 60 * 1000;

struct MgmtSetContext
{
    bool  mInvoked;
    Error mError;
};

static void HandleMgmtSetResponse(otError aResult, void *aContext)
{
    MgmtSetContext *context = static_cast<MgmtSetContext *>(aContext);

    context->mInvoked = true;
    context->mError   = static_cast<Error>(aResult);
}

static void VerifyActiveDatasetPreserved(Node &aNode, const MeshCoP::Dataset::Info &aBaseline)
{
    MeshCoP::Dataset       dataset;
    MeshCoP::Dataset::Info info;

    VerifyOrQuit(aNode.Get<MeshCoP::ActiveDatasetManager>().IsCommissioned());
    SuccessOrQuit(aNode.Get<MeshCoP::ActiveDatasetManager>().Read(dataset));
    VerifyOrQuit(dataset.ContainsAllRequiredTlvsFor(MeshCoP::Dataset::kActive));

    dataset.ConvertTo(info);
    VerifyOrQuit(info.Get<MeshCoP::Dataset::kNetworkKey>() == aBaseline.Get<MeshCoP::Dataset::kNetworkKey>());
    VerifyOrQuit(info.Get<MeshCoP::Dataset::kChannel>() == aBaseline.Get<MeshCoP::Dataset::kChannel>());
    VerifyOrQuit(info.Get<MeshCoP::Dataset::kPanId>() == aBaseline.Get<MeshCoP::Dataset::kPanId>());
    VerifyOrQuit(info.Get<MeshCoP::Dataset::kExtendedPanId>() == aBaseline.Get<MeshCoP::Dataset::kExtendedPanId>());
    VerifyOrQuit(info.Get<MeshCoP::Dataset::kMeshLocalPrefix>() == aBaseline.Get<MeshCoP::Dataset::kMeshLocalPrefix>());
    VerifyOrQuit(info.Get<MeshCoP::Dataset::kNetworkName>() == aBaseline.Get<MeshCoP::Dataset::kNetworkName>());
    VerifyOrQuit(info.Get<MeshCoP::Dataset::kChannelMask>() == aBaseline.Get<MeshCoP::Dataset::kChannelMask>());
}

void TestNonCommissionerPartialActiveSet(void)
{
    Core                   nexus;
    Node                  &leader = nexus.CreateNode();
    Node                  &router = nexus.CreateNode();
    MeshCoP::Dataset::Info baseline;
    MeshCoP::Dataset::Info partial;
    MeshCoP::Timestamp     timestamp;
    MgmtSetContext         context;
    Pskc                   newPskc;

    leader.SetName("LEADER");
    router.SetName("ROUTER");
    nexus.AdvanceTime(0);

    AllowLinkBetween(leader, router);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    SuccessOrQuit(leader.Get<MeshCoP::ActiveDatasetManager>().Read(baseline));
    baseline.Get<MeshCoP::Dataset::kActiveTimestamp>(timestamp);
    timestamp.SetSeconds(timestamp.GetSeconds() + 10);

    newPskc = baseline.Get<MeshCoP::Dataset::kPskc>();
    newPskc.m8[0] ^= 0xff;

    // Send a partial non-commissioner MGMT_ACTIVE_SET with only ActiveTimestamp, PSKc, and SecurityPolicy.
    partial.Clear();
    partial.Set<MeshCoP::Dataset::kActiveTimestamp>(timestamp);
    partial.Set<MeshCoP::Dataset::kPskc>(newPskc);
    partial.Update<MeshCoP::Dataset::kSecurityPolicy>().SetToDefault();
    partial.Update<MeshCoP::Dataset::kSecurityPolicy>().mNativeCommissioningEnabled = false;

    context.mInvoked = false;
    context.mError   = kErrorFailed;
    SuccessOrQuit(router.Get<MeshCoP::ActiveDatasetManager>().SendSetRequest(partial, nullptr, 0, HandleMgmtSetResponse,
                                                                             &context));

    nexus.AdvanceTime(kResponseTime);
    VerifyOrQuit(context.mInvoked);
    SuccessOrQuit(context.mError);

    Node *nodes[] = {&leader, &router};
    for (Node *node : nodes)
    {
        MeshCoP::Dataset::Info updated;

        VerifyActiveDatasetPreserved(*node, baseline);
        SuccessOrQuit(node->Get<MeshCoP::ActiveDatasetManager>().Read(updated));
        VerifyOrQuit(updated.Get<MeshCoP::Dataset::kPskc>() == newPskc);
        VerifyOrQuit(!updated.Get<MeshCoP::Dataset::kSecurityPolicy>().mNativeCommissioningEnabled);
    }

    // Verify both nodes remain commissioned and recover connectivity after a reboot.
    leader.Reset();
    router.Reset();
    AllowLinkBetween(leader, router);

    leader.Get<ThreadNetif>().Up();
    SuccessOrQuit(leader.Get<Mle::Mle>().Start());
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Get<ThreadNetif>().Up();
    SuccessOrQuit(router.Get<Mle::Mle>().Start());
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    nexus.SendAndVerifyEchoRequest(router, leader.Get<Mle::Mle>().GetMeshLocalEid());
}

void TestNonCommissionerPartialActiveSetConnectivityChange(void)
{
    Core                   nexus;
    Node                  &leader = nexus.CreateNode();
    Node                  &router = nexus.CreateNode();
    MeshCoP::Dataset::Info baseline;
    MeshCoP::Dataset::Info partial;
    MeshCoP::Dataset       pending;
    MeshCoP::Dataset::Info pendingInfo;
    MeshCoP::Timestamp     timestamp;
    MgmtSetContext         context;
    NetworkKey             newKey;

    leader.SetName("LEADER");
    router.SetName("ROUTER");
    nexus.AdvanceTime(0);

    AllowLinkBetween(leader, router);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    SuccessOrQuit(leader.Get<MeshCoP::ActiveDatasetManager>().Read(baseline));
    baseline.Get<MeshCoP::Dataset::kActiveTimestamp>(timestamp);
    timestamp.SetSeconds(timestamp.GetSeconds() + 10);

    newKey = baseline.Get<MeshCoP::Dataset::kNetworkKey>();
    newKey.m8[0] ^= 0xff;

    // Connectivity-affecting MGMT_ACTIVE_SET is staged via Pending Dataset and must retain all TLVs.
    partial.Clear();
    partial.Set<MeshCoP::Dataset::kActiveTimestamp>(timestamp);
    partial.Set<MeshCoP::Dataset::kNetworkKey>(newKey);

    context.mInvoked = false;
    context.mError   = kErrorFailed;
    SuccessOrQuit(router.Get<MeshCoP::ActiveDatasetManager>().SendSetRequest(partial, nullptr, 0, HandleMgmtSetResponse,
                                                                             &context));

    nexus.AdvanceTime(kResponseTime);
    VerifyOrQuit(context.mInvoked);
    SuccessOrQuit(context.mError);

    VerifyActiveDatasetPreserved(leader, baseline);
    SuccessOrQuit(leader.Get<MeshCoP::PendingDatasetManager>().Read(pending));
    VerifyOrQuit(pending.ContainsAllRequiredTlvsFor(MeshCoP::Dataset::kPending));

    pending.ConvertTo(pendingInfo);
    VerifyOrQuit(pendingInfo.Get<MeshCoP::Dataset::kNetworkKey>() == newKey);
    VerifyOrQuit(pendingInfo.Get<MeshCoP::Dataset::kPanId>() == baseline.Get<MeshCoP::Dataset::kPanId>());
    VerifyOrQuit(pendingInfo.Get<MeshCoP::Dataset::kChannel>() == baseline.Get<MeshCoP::Dataset::kChannel>());
}

void TestNonCommissionerPartialPendingSet(void)
{
    Core                   nexus;
    Node                  &leader = nexus.CreateNode();
    Node                  &router = nexus.CreateNode();
    MeshCoP::Dataset::Info baseline;
    MeshCoP::Dataset::Info partial;
    MeshCoP::Dataset       pending;
    MeshCoP::Timestamp     activeTimestamp;
    MeshCoP::Timestamp     pendingTimestamp;
    MgmtSetContext         context;
    Mac::PanId             newPanId;

    leader.SetName("LEADER");
    router.SetName("ROUTER");
    nexus.AdvanceTime(0);

    AllowLinkBetween(leader, router);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    SuccessOrQuit(leader.Get<MeshCoP::ActiveDatasetManager>().Read(baseline));
    baseline.Get<MeshCoP::Dataset::kActiveTimestamp>(activeTimestamp);
    activeTimestamp.SetSeconds(activeTimestamp.GetSeconds() + 20);

    pendingTimestamp.Clear();
    pendingTimestamp.SetSeconds(10);

    newPanId = (baseline.Get<MeshCoP::Dataset::kPanId>() == 0x1234) ? 0x5678 : 0x1234;

    // Send a partial non-commissioner MGMT_PENDING_SET with only timestamps, delay, and PAN ID.
    partial.Clear();
    partial.Set<MeshCoP::Dataset::kActiveTimestamp>(activeTimestamp);
    partial.Set<MeshCoP::Dataset::kPendingTimestamp>(pendingTimestamp);
    partial.Set<MeshCoP::Dataset::kDelay>(kPendingDelayMs);
    partial.Set<MeshCoP::Dataset::kPanId>(newPanId);

    context.mInvoked = false;
    context.mError   = kErrorFailed;
    SuccessOrQuit(router.Get<MeshCoP::PendingDatasetManager>().SendSetRequest(partial, nullptr, 0,
                                                                              HandleMgmtSetResponse, &context));

    nexus.AdvanceTime(kResponseTime);
    VerifyOrQuit(context.mInvoked);
    SuccessOrQuit(context.mError);

    SuccessOrQuit(leader.Get<MeshCoP::PendingDatasetManager>().Read(pending));
    VerifyOrQuit(pending.ContainsAllRequiredTlvsFor(MeshCoP::Dataset::kPending));

    // Advance past the delay timer so the Pending Dataset becomes Active on both nodes.
    nexus.AdvanceTime(kPendingDelayMs + kResponseTime);

    Node *nodes[] = {&leader, &router};
    for (Node *node : nodes)
    {
        MeshCoP::Dataset       active;
        MeshCoP::Dataset::Info info;

        VerifyOrQuit(node->Get<MeshCoP::ActiveDatasetManager>().IsCommissioned());
        SuccessOrQuit(node->Get<MeshCoP::ActiveDatasetManager>().Read(active));
        VerifyOrQuit(active.ContainsAllRequiredTlvsFor(MeshCoP::Dataset::kActive));

        active.ConvertTo(info);
        VerifyOrQuit(info.Get<MeshCoP::Dataset::kPanId>() == newPanId);
        VerifyOrQuit(info.Get<MeshCoP::Dataset::kNetworkKey>() == baseline.Get<MeshCoP::Dataset::kNetworkKey>());
        VerifyOrQuit(info.Get<MeshCoP::Dataset::kChannel>() == baseline.Get<MeshCoP::Dataset::kChannel>());
        VerifyOrQuit(info.Get<MeshCoP::Dataset::kExtendedPanId>() == baseline.Get<MeshCoP::Dataset::kExtendedPanId>());
        VerifyOrQuit(info.Get<MeshCoP::Dataset::kMeshLocalPrefix>() ==
                     baseline.Get<MeshCoP::Dataset::kMeshLocalPrefix>());
        VerifyOrQuit(info.Get<MeshCoP::Dataset::kNetworkName>() == baseline.Get<MeshCoP::Dataset::kNetworkName>());
        VerifyOrQuit(info.Get<MeshCoP::Dataset::kChannelMask>() == baseline.Get<MeshCoP::Dataset::kChannelMask>());
    }
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestNonCommissionerPartialActiveSet();
    ot::Nexus::TestNonCommissionerPartialActiveSetConnectivityChange();
    ot::Nexus::TestNonCommissionerPartialPendingSet();
    printf("All tests passed\n");
    return 0;
}
