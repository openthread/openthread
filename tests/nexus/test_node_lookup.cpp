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

static constexpr uint32_t kFormTime           = 13 * 1000;
static constexpr uint32_t kAttachAsChildTime  = 5 * 1000;
static constexpr uint32_t kAttachToRouterTime = 200 * 1000;
static constexpr uint32_t kSedPollPeriod      = 200;

struct TaskletTestContext
{
    uint32_t        mReentrantCount;
    uint32_t        mMaxReentrantCount;
    uint32_t        mChainedCount;
    TaskletContext *mChainedTasklet;
};

static void HandleReentrantTasklet(Tasklet &aTasklet)
{
    TaskletTestContext *context =
        static_cast<TaskletTestContext *>(static_cast<TaskletContext &>(aTasklet).GetContext());

    context->mReentrantCount++;

    if (context->mReentrantCount == 1)
    {
        context->mChainedTasklet->Post();
    }

    if (context->mReentrantCount < context->mMaxReentrantCount)
    {
        aTasklet.Post();
    }
}

static void HandleChainedTasklet(Tasklet &aTasklet)
{
    TaskletTestContext *context =
        static_cast<TaskletTestContext *>(static_cast<TaskletContext &>(aTasklet).GetContext());

    context->mChainedCount++;
}

static Mac::ExtAddress MakeExtAddress(uint8_t aLastByte)
{
    Mac::ExtAddress extAddress;

    extAddress.Clear();
    extAddress.m8[0] = 0x02;
    extAddress.m8[6] = 0xbe;
    extAddress.m8[7] = aLastByte;

    return extAddress;
}

void TestFindNodeById(void)
{
    Core nexus;

    Log("---------------------------------------------------------------------------------------");
    Log("TestFindNodeById");

    VerifyOrQuit(nexus.FindNodeById(0) == nullptr);
    VerifyOrQuit(nexus.FindNodeById(kInvalidNodeId) == nullptr);

    {
        Node &node0 = nexus.CreateNode();
        Node &node1 = nexus.CreateNode();
        Node &node2 = nexus.CreateNode();
        Node &node3 = nexus.CreateNode();

        VerifyOrQuit(nexus.FindNodeById(node0.GetId()) == &node0);
        VerifyOrQuit(nexus.FindNodeById(node1.GetId()) == &node1);
        VerifyOrQuit(nexus.FindNodeById(node2.GetId()) == &node2);
        VerifyOrQuit(nexus.FindNodeById(node3.GetId()) == &node3);
        VerifyOrQuit(nexus.FindNodeById(node3.GetId() + 1) == nullptr);
        VerifyOrQuit(nexus.FindNodeById(999) == nullptr);
        VerifyOrQuit(nexus.FindNodeById(kInvalidNodeId) == nullptr);

        node1.Reset();
        VerifyOrQuit(nexus.FindNodeById(node1.GetId()) == &node1);
    }

    nexus.Reset();
    VerifyOrQuit(nexus.FindNodeById(0) == nullptr);
    VerifyOrQuit(nexus.FindNodeById(1) == nullptr);
    VerifyOrQuit(nexus.FindNodeById(2) == nullptr);
    VerifyOrQuit(nexus.FindNodeById(3) == nullptr);

    {
        Node &newNode = nexus.CreateNode();

        VerifyOrQuit(newNode.GetId() == 0);
        VerifyOrQuit(nexus.FindNodeById(0) == &newNode);
        VerifyOrQuit(nexus.FindNodeById(1) == nullptr);
    }
}

void TestFindNodeByExtAddress(void)
{
    Core            nexus;
    Mac::ExtAddress ext0Initial;
    Mac::ExtAddress ext1Initial;
    Mac::ExtAddress ext2Initial;
    Mac::ExtAddress customAddr1 = MakeExtAddress(0x01);
    Mac::ExtAddress customAddr2 = MakeExtAddress(0x02);
    Mac::ExtAddress customAddr3 = MakeExtAddress(0x03);
    Mac::ExtAddress unknownAddr = MakeExtAddress(0xff);
    Mac::ExtAddress resetExt0;
    Mac::ExtAddress resetExt1;
    Mac::ExtAddress leaderExt;

    Log("---------------------------------------------------------------------------------------");
    Log("TestFindNodeByExtAddress");

    VerifyOrQuit(nexus.FindNodeByExtAddress(unknownAddr) == nullptr);

    {
        Node &node0 = nexus.CreateNode();
        Node &node1 = nexus.CreateNode();
        Node &node2 = nexus.CreateNode();
        Node *found;

        ext0Initial = node0.Get<Mac::Mac>().GetExtAddress();
        ext1Initial = node1.Get<Mac::Mac>().GetExtAddress();
        ext2Initial = node2.Get<Mac::Mac>().GetExtAddress();

        VerifyOrQuit(nexus.FindNodeByExtAddress(ext0Initial) == &node0);
        VerifyOrQuit(nexus.FindNodeByExtAddress(ext1Initial) == &node1);
        VerifyOrQuit(nexus.FindNodeByExtAddress(ext2Initial) == &node2);
        VerifyOrQuit(nexus.FindNodeByExtAddress(unknownAddr) == nullptr);

        node0.Get<ThreadNetif>().SetExtAddress(customAddr1);
        SuccessOrQuit(otLinkSetExtendedAddress(&node1.GetInstance(), &customAddr2));

        if ((ext0Initial != customAddr1) && (ext0Initial != customAddr2) && (ext0Initial != ext2Initial))
        {
            VerifyOrQuit(nexus.FindNodeByExtAddress(ext0Initial) == nullptr);
        }

        if ((ext1Initial != customAddr1) && (ext1Initial != customAddr2) && (ext1Initial != ext2Initial))
        {
            VerifyOrQuit(nexus.FindNodeByExtAddress(ext1Initial) == nullptr);
        }

        VerifyOrQuit(nexus.FindNodeByExtAddress(customAddr1) == &node0);
        VerifyOrQuit(nexus.FindNodeByExtAddress(customAddr2) == &node1);
        VerifyOrQuit(nexus.FindNodeByExtAddress(ext2Initial) == &node2);

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
        node0.Get<Mac::SubMac>().SetExtAddress(customAddr1);
        VerifyOrQuit(nexus.FindNodeByExtAddress(customAddr1) == &node0);
#endif

        node1.Get<ThreadNetif>().SetExtAddress(customAddr1);
        found = nexus.FindNodeByExtAddress(customAddr1);
        VerifyOrQuit((found == &node0) || (found == &node1));
        VerifyOrQuit(nexus.FindNodeByExtAddress(customAddr2) == nullptr);

        node1.Get<ThreadNetif>().SetExtAddress(customAddr3);
        VerifyOrQuit(nexus.FindNodeByExtAddress(customAddr1) == &node0);
        VerifyOrQuit(nexus.FindNodeByExtAddress(customAddr3) == &node1);

        node1.Get<ThreadNetif>().SetExtAddress(customAddr1);
        node1.Reset();
        resetExt1 = node1.Get<Mac::Mac>().GetExtAddress();
        VerifyOrQuit(nexus.FindNodeByExtAddress(customAddr1) == &node0);
        VerifyOrQuit(nexus.FindNodeByExtAddress(resetExt1) == &node1);

        node0.Reset();
        resetExt0 = node0.Get<Mac::Mac>().GetExtAddress();
        VerifyOrQuit(nexus.FindNodeByExtAddress(resetExt0) == &node0);

        if ((resetExt0 != customAddr1) && (resetExt1 != customAddr1))
        {
            VerifyOrQuit(nexus.FindNodeByExtAddress(customAddr1) == nullptr);
        }

        node2.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(node2.Get<Mle::Mle>().IsLeader());

        leaderExt = node2.Get<Mac::Mac>().GetExtAddress();
        VerifyOrQuit(nexus.FindNodeByExtAddress(leaderExt) == &node2);

        node2.Reset();
        VerifyOrQuit(node2.Get<Mac::Mac>().GetExtAddress() == leaderExt);
        VerifyOrQuit(nexus.FindNodeByExtAddress(leaderExt) == &node2);
    }

    nexus.Reset();
    VerifyOrQuit(nexus.FindNodeByExtAddress(resetExt0) == nullptr);
    VerifyOrQuit(nexus.FindNodeByExtAddress(resetExt1) == nullptr);
    VerifyOrQuit(nexus.FindNodeByExtAddress(leaderExt) == nullptr);

    {
        Node &freshNode = nexus.CreateNode();

        VerifyOrQuit(nexus.FindNodeByExtAddress(freshNode.Get<Mac::Mac>().GetExtAddress()) == &freshNode);
    }
}

void TestTaskletsAndNetwork(void)
{
    static constexpr uint32_t kMaxReentrantRuns = 4;

    Core  nexus;
    Node &leader = nexus.CreateNode();
    Node &router = nexus.CreateNode();
    Node &med    = nexus.CreateNode();
    Node &sed    = nexus.CreateNode();

    TaskletTestContext context;
    TaskletContext     chainedTasklet(leader.GetInstance(), HandleChainedTasklet, &context);
    TaskletContext     reentrantTasklet(leader.GetInstance(), HandleReentrantTasklet, &context);

    Log("---------------------------------------------------------------------------------------");
    Log("TestTaskletsAndNetwork");

    nexus.AdvanceTime(0);

    VerifyOrQuit(!leader.mPendingTasklet);
    VerifyOrQuit(!router.mPendingTasklet);

    context.mReentrantCount    = 0;
    context.mMaxReentrantCount = kMaxReentrantRuns;
    context.mChainedCount      = 0;
    context.mChainedTasklet    = &chainedTasklet;

    reentrantTasklet.Post();
    VerifyOrQuit(leader.mPendingTasklet);
    VerifyOrQuit(!router.mPendingTasklet);

    nexus.AdvanceTime(0);

    VerifyOrQuit(context.mReentrantCount == kMaxReentrantRuns);
    VerifyOrQuit(context.mChainedCount == 1);
    VerifyOrQuit(!leader.mPendingTasklet);
    VerifyOrQuit(!otTaskletsArePending(&leader.GetInstance()));

#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    for (Node &node : nexus.GetNodes())
    {
        SuccessOrQuit(node.Get<Dns::Multicast::Core>().SetEnabled(true, 1));
    }
#endif

    leader.Form();
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    med.Join(router, Node::kAsMed);
    sed.Join(router, Node::kAsSed);
    SuccessOrQuit(sed.Get<DataPollSender>().SetExternalPollPeriod(kSedPollPeriod));
    nexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(med.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(sed.Get<Mle::Mle>().IsChild());

    nexus.SendAndVerifyEchoRequest(med, leader.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(leader, med.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(sed, leader.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(leader, sed.Get<Mle::Mle>().GetMeshLocalEid());
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestFindNodeById();
    ot::Nexus::TestFindNodeByExtAddress();
    ot::Nexus::TestTaskletsAndNetwork();
    printf("All tests passed\n");
    return 0;
}
