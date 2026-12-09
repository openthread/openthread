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

class UnitTester
{
public:
    static void SendChildUpdateRequestWithCslAccuracy(Nexus::Node &aParent,
                                                      Nexus::Node &aChild,
                                                      uint8_t      aClockAccuracy,
                                                      uint8_t      aUncertainty)
    {
        Mle::Mle                   &parentMle = aParent.Get<Mle::Mle>();
        Mle::Mle::OwnedTxMessagePtr message;
        Ip6::Address                destination;

        SuccessOrQuit(parentMle.AllocateMessage(Mle::kCommandChildUpdateRequest, message));

        SuccessOrQuit(message->AppendSourceAddressAndLeaderDataTlvs());
        SuccessOrQuit(Tlv::Append<Mle::CslClockAccuracyTlv>(
            *message, Mle::CslClockAccuracyTlvValue(aClockAccuracy, aUncertainty)));

        destination.InitAsLinkLocalAddress(aChild.Get<Mac::Mac>().GetExtAddress());
        SuccessOrQuit(message.SendTo(destination));
    }
};

namespace Nexus {

/**
 * Time to advance for a node to form a network and become leader, in milliseconds.
 */
static constexpr uint32_t kFormNetworkTime = 13 * 1000;

/**
 * Time to advance for a node to join as a child and upgrade to a router, in milliseconds.
 */
static constexpr uint32_t kAttachToRouterTime = 200 * 1000;

/**
 * Time to advance for a node to join as a child.
 */
static constexpr uint32_t kAttachAsChildTime = 5 * 1000;

/**
 * The number of pings to send to advance the frame counter beyond the storage threshold.
 */
static constexpr uint16_t kNumPings = 1010;

static constexpr uint32_t kCslPeriodMs       = 100;
static constexpr uint16_t kCslPeriod         = kCslPeriodMs * 1000 / OT_US_PER_TEN_SYMBOLS;
static constexpr uint8_t  kTestClockAccuracy = 42;
static constexpr uint8_t  kTestUncertainty   = 123;

void TestReset(void)
{
    Core nexus;

    Node &leader = nexus.CreateNode();
    Node &router = nexus.CreateNode();
    Node &ed     = nexus.CreateNode();
    Node &ssed   = nexus.CreateNode();

    leader.SetName("Leader");
    router.SetName("Router");
    ed.SetName("ED");
    ssed.SetName("SSED");

    nexus.AdvanceTime(0);

    // Set up allowlists to enforce Leader <-> Router <-> ED topology
    AllowLinkBetween(leader, router);
    AllowLinkBetween(router, ed);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

    Log("---------------------------------------------------------------------------------------");
    Log("Forming network");

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    ed.Join(router, Node::kAsMed);
    nexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(ed.Get<Mle::Mle>().IsChild());

    nexus.AdvanceTime(10 * 1000); // Extra time to stabilize

    const Ip6::Address &leaderRloc = leader.Get<Mle::Mle>().GetMeshLocalRloc();

    Log("---------------------------------------------------------------------------------------");
    Log("Sending %u pings from ED to Leader", kNumPings);

    for (uint16_t i = 0; i < kNumPings; i++)
    {
        // Use a 500ms timeout for each ping to ensure it has enough time in a multi-hop setup
        nexus.SendAndVerifyEchoRequest(ed, leaderRloc, 0, Ip6::kDefaultHopLimit, 500);
    }

    Log("---------------------------------------------------------------------------------------");
    Log("Resetting nodes sequentially");

    Log("Resetting Leader");
    leader.Reset();
    AllowLinkBetween(leader, router);
    leader.Get<ThreadNetif>().Up();
    SuccessOrQuit(leader.Get<Mle::Mle>().Start());
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    Log("Resetting Router");
    router.Reset();
    AllowLinkBetween(router, leader);
    AllowLinkBetween(router, ed);
    router.Get<ThreadNetif>().Up();
    SuccessOrQuit(router.Get<Mle::Mle>().Start());
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    Log("Resetting ED");
    ed.Reset();
    AllowLinkBetween(ed, router);
    ed.Get<ThreadNetif>().Up();
    SuccessOrQuit(ed.Get<Mle::Mle>().Start());
    nexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(ed.Get<Mle::Mle>().IsChild());

    nexus.AdvanceTime(10 * 1000); // Extra time to stabilize

    Log("---------------------------------------------------------------------------------------");
    Log("Verifying connectivity after resets");

    // The success of this ping after resets is critical.
    // Since we sent 1010 pings before resets, the frame counters on all nodes
    // have advanced significantly. If a node fails to recover its frame counter
    // from settings after reset, it would start at 0, and its packets would be
    // rejected by its neighbors.
    nexus.SendAndVerifyEchoRequest(ed, leaderRloc);

    Log("---------------------------------------------------------------------------------------");
    Log("Joining SSED and verifying parent CSL accuracy after reset and on Child Update Request");

    AllowLinkBetween(router, ssed);
    ssed.Join(router, Node::kAsSed);
    ssed.Get<Mle::Mle>().SetCslPeriod(kCslPeriod);
    nexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(ssed.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(ssed.Get<Mac::Mac>().IsCslEnabled());
    VerifyOrQuit(ssed.Get<Mle::Mle>().GetParent().GetCslAccuracy().GetClockAccuracy() == 0);
    VerifyOrQuit(ssed.Get<Mac::Mac>().GetCslParentAccuracy().GetClockAccuracy() == 0);

    Log("Resetting SSED and verifying parent CSL accuracy is updated on Child Update Response");
    ssed.Reset();

    // After reset, restored parent and MAC CSL accuracy start at worst-case defaults (255).
    VerifyOrQuit(ssed.Get<Mle::Mle>().GetParent().GetCslAccuracy().GetClockAccuracy() ==
                 Mac::CslAccuracy::kWorstClockAccuracy);
    VerifyOrQuit(ssed.Get<Mac::Mac>().GetCslParentAccuracy().GetClockAccuracy() ==
                 Mac::CslAccuracy::kWorstClockAccuracy);

    AllowLinkBetween(ssed, router);
    ssed.Get<Mle::Mle>().SetCslPeriod(kCslPeriod);
    ssed.Get<ThreadNetif>().Up();
    SuccessOrQuit(ssed.Get<Mle::Mle>().Start());
    nexus.AdvanceTime(kAttachAsChildTime);

    VerifyOrQuit(ssed.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(ssed.Get<Mac::Mac>().IsCslEnabled());
    VerifyOrQuit(ssed.Get<Mle::Mle>().GetParent().GetCslAccuracy().GetClockAccuracy() == 0);
    VerifyOrQuit(ssed.Get<Mac::Mac>().GetCslParentAccuracy().GetClockAccuracy() == 0);

    Log("Verifying parent CSL accuracy is updated on trusted Child Update Request");
    UnitTester::SendChildUpdateRequestWithCslAccuracy(router, ssed, kTestClockAccuracy, kTestUncertainty);
    nexus.AdvanceTime(1 * 1000);

    VerifyOrQuit(ssed.Get<Mle::Mle>().GetParent().GetCslAccuracy().GetClockAccuracy() == kTestClockAccuracy);
    VerifyOrQuit(ssed.Get<Mle::Mle>().GetParent().GetCslAccuracy().GetUncertainty() == kTestUncertainty);
    VerifyOrQuit(ssed.Get<Mac::Mac>().GetCslParentAccuracy().GetClockAccuracy() == kTestClockAccuracy);
    VerifyOrQuit(ssed.Get<Mac::Mac>().GetCslParentAccuracy().GetUncertainty() == kTestUncertainty);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestReset();
    printf("All tests passed\n");
    return 0;
}
