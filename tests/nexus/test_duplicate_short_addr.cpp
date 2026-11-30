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

void TestDuplicateShortAddr(void)
{
    /**
     * Two isolated partitions share the same PAN ID, channel, and RLOC16 short addresses (Router ID 0 -> 0x0000,
     * child RLOC16s 0x0001 and 0x0002). Verify that Nexus delivers unicast frames and selects the matching ACK
     * sender (including SED frame-pending ACKs) for both partitions regardless of node creation order, and that
     * an isolated colliding node does not falsely ACK frames when the real peer stops.
     */

    static constexpr uint32_t kFormTime       = 13 * 1000;
    static constexpr uint32_t kJoinTime       = 10 * 1000;
    static constexpr uint32_t kDetachWaitTime = 5 * 1000;
    static constexpr uint32_t kSedPollPeriod  = 200;

    Core nexus;

    Node &leader1 = nexus.CreateNode();
    Node &med1    = nexus.CreateNode();
    Node &sed1    = nexus.CreateNode();
    Node &leader2 = nexus.CreateNode();
    Node &med2    = nexus.CreateNode();
    Node &sed2    = nexus.CreateNode();

    leader1.SetName("LEADER_1");
    med1.SetName("MED_1");
    sed1.SetName("SED_1");
    leader2.SetName("LEADER_2");
    med2.SetName("MED_2");
    sed2.SetName("SED_2");

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: Form two isolated partitions with colliding Router ID 0 (0x0000) and child RLOC16s");

    AllowLinkBetween(leader1, med1);
    AllowLinkBetween(leader1, sed1);
    AllowLinkBetween(leader2, med2);
    AllowLinkBetween(leader2, sed2);

    SuccessOrQuit(leader1.Get<RouterTable>().SetRouterIdRange(0, 0));
    SuccessOrQuit(leader2.Get<RouterTable>().SetRouterIdRange(0, 0));

    leader1.Form();
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(leader1.Get<Mle::Mle>().IsLeader());
    VerifyOrQuit(leader1.Get<Mle::Mle>().GetRloc16() == 0x0000);

    leader2.Join(leader1);
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(leader2.Get<Mle::Mle>().IsLeader());
    VerifyOrQuit(leader2.Get<Mle::Mle>().GetRloc16() == 0x0000);
    VerifyOrQuit(leader1.Get<Mle::Mle>().GetLeaderData().GetPartitionId() !=
                 leader2.Get<Mle::Mle>().GetLeaderData().GetPartitionId());

    med1.Join(leader1, Node::kAsMed);
    med2.Join(leader2, Node::kAsMed);
    nexus.AdvanceTime(kJoinTime);
    VerifyOrQuit(med1.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(med2.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(med1.Get<Mle::Mle>().GetRloc16() == med2.Get<Mle::Mle>().GetRloc16());

    sed1.Join(leader1, Node::kAsSed);
    sed2.Join(leader2, Node::kAsSed);
    SuccessOrQuit(sed1.Get<DataPollSender>().SetExternalPollPeriod(kSedPollPeriod));
    SuccessOrQuit(sed2.Get<DataPollSender>().SetExternalPollPeriod(kSedPollPeriod));
    nexus.AdvanceTime(kJoinTime);
    VerifyOrQuit(sed1.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(sed2.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(sed1.Get<Mle::Mle>().GetRloc16() == sed2.Get<Mle::Mle>().GetRloc16());

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Verify bidirectional direct and indirect (SED) traffic in both partitions");

    nexus.SendAndVerifyEchoRequest(med1, leader1.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(leader1, med1.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(sed1, leader1.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(leader1, sed1.Get<Mle::Mle>().GetMeshLocalEid());

    nexus.SendAndVerifyEchoRequest(med2, leader2.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(leader2, med2.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(sed2, leader2.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(leader2, sed2.Get<Mle::Mle>().GetMeshLocalEid());

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: Stop LEADER_1 and verify SED_1 detaches without phantom ACKs from LEADER_2");

    // Disable child supervision on SED_1 so detachment can only occur from unacked data polls.
    sed1.Get<SupervisionListener>().SetTimeout(0);

    {
        uint32_t txAcked = sed1.Get<Mac::Mac>().GetCounters().mTxAcked;

        leader1.Get<Mle::Mle>().Stop();
        leader1.Get<ThreadNetif>().Down();
        nexus.AdvanceTime(kDetachWaitTime);

        VerifyOrQuit(sed1.Get<Mac::Mac>().GetCounters().mTxAcked == txAcked);
        VerifyOrQuit(sed1.Get<Mle::Mle>().IsDetached());
    }

    // Partition 2 must remain unaffected.
    nexus.SendAndVerifyEchoRequest(med2, leader2.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(leader2, sed2.Get<Mle::Mle>().GetMeshLocalEid());

    nexus.SaveTestInfo("test_duplicate_short_addr.json");
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestDuplicateShortAddr();
    printf("All tests passed\n");
    return 0;
}
