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
#include <string.h>
#include <vector>

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormTime           = 13 * 1000;
static constexpr uint32_t kAttachAsChildTime  = 5 * 1000;
static constexpr uint32_t kAttachToRouterTime = 200 * 1000;
static constexpr uint32_t kSedPollPeriod      = 200;
static constexpr uint16_t kInfraEchoId        = 0x5151;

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

static void HandleInfraEchoReply(void *aContext, const Ip6::Address &aSource, uint16_t aId, uint16_t aSequence)
{
    OT_UNUSED_VARIABLE(aSource);
    OT_UNUSED_VARIABLE(aSequence);

    if (aId == kInfraEchoId)
    {
        (*static_cast<uint32_t *>(aContext))++;
    }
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

void TestCreateNodeWithId(void)
{
    Core nexus;

    Log("---------------------------------------------------------------------------------------");
    Log("TestCreateNodeWithId");

    {
        Node                     *node0  = nullptr;
        Node                     *node1  = nullptr;
        Node                     *node5  = nullptr;
        Node                     *node10 = nullptr;
        Node                     *node15 = nullptr;
        Node                     *node20 = nullptr;
        Node                     *reused = nullptr;
        Node                     *edge   = nullptr;
        Node                     *outNode;
        otExtAddress              eui64Zero;
        otExtAddress              eui64High;
        InfraIf::LinkLayerAddress macZero;
        InfraIf::LinkLayerAddress macHigh;
#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
        uint16_t prevTrelPort;
#endif

        SuccessOrQuit(nexus.CreateNodeWithId(1, node1));
        VerifyOrQuit(node1 != nullptr);
        VerifyOrQuit(node1->GetId() == 1);
        VerifyOrQuit(nexus.FindNodeById(1) == node1);
        VerifyOrQuit(nexus.FindNodeById(0) == nullptr);

        {
            Node &node2 = nexus.CreateNode();

            VerifyOrQuit(node2.GetId() == 2);
            VerifyOrQuit(nexus.FindNodeById(2) == &node2);
        }

        SuccessOrQuit(nexus.CreateNodeWithId(10, node10));
        VerifyOrQuit(node10 != nullptr);
        VerifyOrQuit(node10->GetId() == 10);
        VerifyOrQuit(nexus.FindNodeById(10) == node10);

        {
            Node &node11 = nexus.CreateNode();

            VerifyOrQuit(node11.GetId() == 11);
            VerifyOrQuit(nexus.FindNodeById(11) == &node11);
        }

        SuccessOrQuit(nexus.CreateNodeWithId(5, node5));
        VerifyOrQuit(node5 != nullptr);
        VerifyOrQuit(node5->GetId() == 5);
        VerifyOrQuit(nexus.FindNodeById(5) == node5);

        {
            Node &node12 = nexus.CreateNode();

            VerifyOrQuit(node12.GetId() == 12);
            VerifyOrQuit(nexus.FindNodeById(12) == &node12);
        }

        SuccessOrQuit(nexus.CreateNodeWithId(20, node20));
        VerifyOrQuit(node20 != nullptr);
        VerifyOrQuit(node20->GetId() == 20);

        SuccessOrQuit(nexus.CreateNodeWithId(15, node15));
        VerifyOrQuit(node15 != nullptr);
        VerifyOrQuit(node15->GetId() == 15);

        {
            Node &node21 = nexus.CreateNode();

            VerifyOrQuit(node21.GetId() == 21);
#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
            prevTrelPort = node21.mTrel.mUdpPort;
#endif
        }

        outNode = node1;
        VerifyOrQuit(nexus.CreateNodeWithId(1, outNode) == kErrorAlready);
        VerifyOrQuit(outNode == nullptr);
        VerifyOrQuit(nexus.FindNodeById(1) == node1);

        outNode = node1;
        VerifyOrQuit(nexus.CreateNodeWithId(2, outNode) == kErrorAlready);
        VerifyOrQuit(outNode == nullptr);

        outNode = node1;
        VerifyOrQuit(nexus.CreateNodeWithId(5, outNode) == kErrorAlready);
        VerifyOrQuit(outNode == nullptr);

        outNode = node1;
        VerifyOrQuit(nexus.CreateNodeWithId(kBroadcastNodeId, outNode) == kErrorInvalidArgs);
        VerifyOrQuit(outNode == nullptr);
        VerifyOrQuit(nexus.FindNodeById(kBroadcastNodeId) == nullptr);

        outNode = node1;
        VerifyOrQuit(nexus.CreateNodeWithId(kInvalidNodeId, outNode) == kErrorInvalidArgs);
        VerifyOrQuit(outNode == nullptr);
        VerifyOrQuit(nexus.FindNodeById(kInvalidNodeId) == nullptr);

        SuccessOrQuit(nexus.RemoveNode(5));
        VerifyOrQuit(nexus.FindNodeById(5) == nullptr);

        SuccessOrQuit(nexus.CreateNodeWithId(5, reused));
        VerifyOrQuit(reused != nullptr);
        VerifyOrQuit(reused->GetId() == 5);
        VerifyOrQuit(nexus.FindNodeById(5) == reused);

#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
        VerifyOrQuit(reused->mTrel.mUdpPort == static_cast<uint16_t>(prevTrelPort + 1));
#endif

        {
            Node &node22 = nexus.CreateNode();

            VerifyOrQuit(node22.GetId() == 22);
        }

        SuccessOrQuit(nexus.CreateNodeWithId(0, node0));
        VerifyOrQuit(node0 != nullptr);
        VerifyOrQuit(node0->GetId() == 0);

        SuccessOrQuit(nexus.CreateNodeWithId(kBroadcastNodeId - 1, edge));
        VerifyOrQuit(edge != nullptr);
        VerifyOrQuit(edge->GetId() == kBroadcastNodeId - 1);

        {
            Node &nodeAfterBroadcast = nexus.CreateNode();

            VerifyOrQuit(nodeAfterBroadcast.GetId() == kBroadcastNodeId + 1);
            VerifyOrQuit(nexus.FindNodeById(kBroadcastNodeId) == nullptr);
            VerifyOrQuit(nexus.FindNodeById(kBroadcastNodeId + 1) == &nodeAfterBroadcast);

            otLinkGetFactoryAssignedIeeeEui64(&node0->GetInstance(), &eui64Zero);
            otLinkGetFactoryAssignedIeeeEui64(&nodeAfterBroadcast.GetInstance(), &eui64High);
            VerifyOrQuit(AsCoreType(&eui64Zero) != AsCoreType(&eui64High));
            VerifyOrQuit(eui64High.m8[4] == 0x00);
            VerifyOrQuit(eui64High.m8[5] == 0x01);
            VerifyOrQuit(eui64High.m8[6] == 0x00);
            VerifyOrQuit(eui64High.m8[7] == 0x00);

            node0->mInfraIf.GetLinkLayerAddress(macZero);
            nodeAfterBroadcast.mInfraIf.GetLinkLayerAddress(macHigh);
            VerifyOrQuit(macZero.mLength == 6);
            VerifyOrQuit(macHigh.mLength == 6);
            VerifyOrQuit(memcmp(macZero.mAddress, macHigh.mAddress, macZero.mLength) != 0);
            VerifyOrQuit(macHigh.mAddress[2] == 0x00);
            VerifyOrQuit(macHigh.mAddress[3] == 0x01);
            VerifyOrQuit(macHigh.mAddress[4] == 0x00);
            VerifyOrQuit(macHigh.mAddress[5] == 0x00);
            VerifyOrQuit(node0->mInfraIf.GetLinkLocalAddress() != nodeAfterBroadcast.mInfraIf.GetLinkLocalAddress());
        }
    }

    nexus.Reset();

    {
        Node                     *nodeMax  = nullptr;
        Node                     *nodeHigh = nullptr;
        Node                     *nodePrev = nullptr;
        otExtAddress              eui64Max;
        InfraIf::LinkLayerAddress macMax;

        {
            Node &first = nexus.CreateNode();

            VerifyOrQuit(first.GetId() == 0);
        }

        SuccessOrQuit(nexus.CreateNodeWithId(kInvalidNodeId - 1, nodeMax));
        VerifyOrQuit(nodeMax != nullptr);
        VerifyOrQuit(nodeMax->GetId() == kInvalidNodeId - 1);

        otLinkGetFactoryAssignedIeeeEui64(&nodeMax->GetInstance(), &eui64Max);
        VerifyOrQuit(eui64Max.m8[4] == 0xff);
        VerifyOrQuit(eui64Max.m8[5] == 0xff);
        VerifyOrQuit(eui64Max.m8[6] == 0xff);
        VerifyOrQuit(eui64Max.m8[7] == 0xfe);

        nodeMax->mInfraIf.GetLinkLayerAddress(macMax);
        VerifyOrQuit(macMax.mLength == 6);
        VerifyOrQuit(macMax.mAddress[2] == 0xff);
        VerifyOrQuit(macMax.mAddress[3] == 0xff);
        VerifyOrQuit(macMax.mAddress[4] == 0xff);
        VerifyOrQuit(macMax.mAddress[5] == 0xfe);

        {
            Node &afterWrap = nexus.CreateNode();

            VerifyOrQuit(afterWrap.GetId() == 1);
        }

        SuccessOrQuit(nexus.CreateNodeWithId(kBroadcastNodeId + 1, nodeHigh));
        VerifyOrQuit(nodeHigh != nullptr);

        SuccessOrQuit(nexus.RemoveNode(kInvalidNodeId - 1));
        SuccessOrQuit(nexus.CreateNodeWithId(kInvalidNodeId - 1, nodeMax));
        VerifyOrQuit(nodeMax != nullptr);

        SuccessOrQuit(nexus.CreateNodeWithId(kBroadcastNodeId - 2, nodePrev));
        VerifyOrQuit(nodePrev != nullptr);

        {
            Node &beforeBroadcast = nexus.CreateNode();
            Node &afterOccupied   = nexus.CreateNode();

            VerifyOrQuit(beforeBroadcast.GetId() == kBroadcastNodeId - 1);
            VerifyOrQuit(afterOccupied.GetId() == kBroadcastNodeId + 2);
        }
    }
}

void TestCreateNodeWithIdNetwork(void)
{
    static constexpr uint32_t kLeaderId = 1;
    static constexpr uint32_t kChildId  = 5;

    Core                      nexus;
    Node                     *leader          = nullptr;
    Node                     *child           = nullptr;
    Node                     *reused          = nullptr;
    uint32_t                  infraReplyCount = 0;
    std::vector<uint32_t>     spatialNodes;
    InfraIf::LinkLayerAddress leaderMac;
    InfraIf::LinkLayerAddress childMac;

    Log("---------------------------------------------------------------------------------------");
    Log("TestCreateNodeWithIdNetwork");

    SuccessOrQuit(nexus.CreateNodeWithId(kLeaderId, leader));
    SuccessOrQuit(nexus.CreateNodeWithId(kChildId, child));
    VerifyOrQuit(leader != nullptr);
    VerifyOrQuit(child != nullptr);

    VerifyOrQuit(nexus.FindNodeById(0) == nullptr);
    VerifyOrQuit(nexus.FindNodeById(kLeaderId) == leader);
    VerifyOrQuit(nexus.FindNodeById(kChildId) == child);

    leader->SetPosition(0.0f, 0.0f, 0.0f);
    child->SetPosition(10.0f, 0.0f, 0.0f);

    VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 2);
    nexus.GetSpatialIndex().QueryRadius(Position{0.0, 0.0, 0.0}, -1.0, spatialNodes);
    VerifyOrQuit(spatialNodes.size() == 2);
    VerifyOrQuit(spatialNodes[0] == kLeaderId);
    VerifyOrQuit(spatialNodes[1] == kChildId);

    leader->mInfraIf.GetLinkLayerAddress(leaderMac);
    child->mInfraIf.GetLinkLayerAddress(childMac);
    VerifyOrQuit(leaderMac.mLength == 6);
    VerifyOrQuit(childMac.mLength == 6);
    VerifyOrQuit(memcmp(leaderMac.mAddress, childMac.mAddress, leaderMac.mLength) != 0);
    VerifyOrQuit(leaderMac.mAddress[5] == kLeaderId);
    VerifyOrQuit(childMac.mAddress[5] == kChildId);
    VerifyOrQuit(leader->mInfraIf.GetLinkLocalAddress() != child->mInfraIf.GetLinkLocalAddress());

    leader->mInfraIf.SetEchoReplyHandler(HandleInfraEchoReply, &infraReplyCount);
    leader->mInfraIf.SendEchoRequest(leader->mInfraIf.GetLinkLocalAddress(), child->mInfraIf.GetLinkLocalAddress(),
                                     kInfraEchoId, 8);
    nexus.AdvanceTime(100);
    VerifyOrQuit(infraReplyCount == 1);
    leader->mInfraIf.SetEchoReplyHandler(nullptr, nullptr);

#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    for (Node &node : nexus.GetNodes())
    {
        SuccessOrQuit(node.Get<Dns::Multicast::Core>().SetEnabled(true, 1));
    }
#endif

    leader->Form();
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(leader->Get<Mle::Mle>().IsLeader());

    child->Join(*leader, Node::kAsMed);
    nexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(child->Get<Mle::Mle>().IsChild());

    nexus.SendAndVerifyEchoRequest(*child, leader->Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(*leader, child->Get<Mle::Mle>().GetMeshLocalEid());

    SuccessOrQuit(nexus.RemoveNode(kChildId));
    VerifyOrQuit(nexus.FindNodeById(kChildId) == nullptr);
    VerifyOrQuit(nexus.FindNodeById(kLeaderId) == leader);
    VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 1);
    nexus.GetSpatialIndex().QueryRadius(Position{0.0, 0.0, 0.0}, -1.0, spatialNodes);
    VerifyOrQuit(spatialNodes.size() == 1);
    VerifyOrQuit(spatialNodes[0] == kLeaderId);

    SuccessOrQuit(nexus.CreateNodeWithId(kChildId, reused));
    VerifyOrQuit(reused != nullptr);
    VerifyOrQuit(reused->GetId() == kChildId);
    VerifyOrQuit(nexus.FindNodeById(kChildId) == reused);
    VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 2);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestFindNodeById();
    ot::Nexus::TestFindNodeByExtAddress();
    ot::Nexus::TestTaskletsAndNetwork();
    ot::Nexus::TestCreateNodeWithId();
    ot::Nexus::TestCreateNodeWithIdNetwork();
    printf("All tests passed\n");
    return 0;
}
