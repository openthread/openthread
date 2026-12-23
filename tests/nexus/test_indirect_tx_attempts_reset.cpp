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

static constexpr uint32_t kFormNetworkTime  = 13 * 1000;
static constexpr uint32_t kAttachAsSsedTime = 20 * 1000;
static constexpr uint32_t kCslSyncTime      = 10 * 1000;
static constexpr uint32_t kCslPeriodMs      = 2000;
static constexpr uint16_t kCslPeriod        = kCslPeriodMs * 1000 / OT_US_PER_TEN_SYMBOLS;
static constexpr uint32_t kPollInterval     = 50;
static constexpr uint16_t kIdentifierX      = 0x1111;
static constexpr uint16_t kIdentifierY      = 0x2222;
static constexpr uint16_t kPayloadSizeX     = 40;
static constexpr uint16_t kPayloadSizeY     = 20;

enum TxTrigger : uint8_t
{
    kDataPoll,
    kCsl,
};

struct TestContext
{
    uint32_t mLeaderId;
    uint32_t mSsedId;
    bool     mDropAcks;
    bool     mIsLastFrameValid;
    uint8_t  mLastSequenceNum;
    uint32_t mLastFrameCounter;
    uint16_t mEchoYCount;
};

static void HandleRadioFrame(const RadioPacketInfo &aInfo,
                             std::vector<uint8_t>  &aPsdu,
                             PacketAction          &aAction,
                             void                  *aContext)
{
    TestContext &context = *static_cast<TestContext *>(aContext);

    if (aInfo.mIsAck)
    {
        // Drop the acks from the SSED to the Leader.
        aAction.mDrop = context.mDropAcks && (aInfo.mTxNodeId == context.mSsedId);
    }
    else if ((aInfo.mTxNodeId == context.mLeaderId) && (aInfo.mRxNodeId == context.mSsedId))
    {
        Mac::RxFrame            frame;
        Mac::RxFrame::ParseInfo frameInfo;

        ClearAllBytes(frame);
        frame.mPsdu   = aPsdu.data();
        frame.mLength = static_cast<uint16_t>(aPsdu.size());

        SuccessOrExit(frameInfo.ParseFrom(frame, Mac::Frame::kParseFully));
        VerifyOrExit(frameInfo.mType == Mac::Frame::kTypeData);
        VerifyOrExit(!frameInfo.mAddrs.mDestination.IsBroadcast());
        VerifyOrExit(frameInfo.mIsSecurityEnabled);

        context.mIsLastFrameValid = true;
        context.mLastSequenceNum  = frameInfo.mSequenceNum;
        context.mLastFrameCounter = frameInfo.mFrameCounter;
        Log("  Leader -> SSED: seq %u, frame counter %lu", frameInfo.mSequenceNum, ToUlong(frameInfo.mFrameCounter));
    }

exit:
    return;
}

static void HandleIcmp(void                *aContext,
                       otMessage           *aMessage,
                       const otMessageInfo *aMessageInfo,
                       const otIcmp6Header *aIcmpHeader)
{
    TestContext            &context = *static_cast<TestContext *>(aContext);
    const Ip6::Icmp6Header *header  = AsCoreTypePtr(aIcmpHeader);

    OT_UNUSED_VARIABLE(aMessage);
    OT_UNUSED_VARIABLE(aMessageInfo);

    if ((header->GetType() == Ip6::Icmp6Header::kTypeEchoRequest) && (header->GetId() == kIdentifierY))
    {
        context.mEchoYCount++;
    }
}

void TestIndirectTxAttemptsReset(TxTrigger aTxTrigger)
{
    /**
     * Checks that a new indirect frame is not sent as a retransmission of the previous one, when the previous one was
     * dropped after it failed over CSL and then reached the max number of data poll triggered attempts.
     *
     * - The Leader sends frame X to an SSED. The SSED receives X but its acks are lost.
     * - X fails once over CSL and then on every data poll, until the Leader drops X.
     * - Acks are no longer lost. The Leader sends frame Y, which must use its own sequence number and frame counter,
     *   and must be received by the SSED. `aTxTrigger` selects whether a data poll or CSL triggers the tx of Y.
     */

    Core               nexus;
    Node              &leader = nexus.CreateNode();
    Node              &ssed   = nexus.CreateNode();
    Child             *child;
    TestContext        context;
    Ip6::Icmp::Handler icmpHandler(HandleIcmp, &context);
    uint8_t            sequenceNumX;
    uint32_t           frameCounterX;

    leader.SetName("LEADER");
    ssed.SetName("SSED");

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: Form network, attach SSED and enable CSL (period %lu ms)", ToUlong(kCslPeriodMs));

    AllowLinkBetween(leader, ssed);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    ssed.Join(leader, Node::kAsSed);
    nexus.AdvanceTime(kAttachAsSsedTime);
    VerifyOrQuit(ssed.Get<Mle::Mle>().IsChild());

    ssed.Get<Mle::Mle>().SetCslPeriod(kCslPeriod);
    nexus.AdvanceTime(kCslSyncTime);
    VerifyOrQuit(ssed.Get<Mac::Mac>().IsCslEnabled());

    child = leader.Get<ChildTable>().FindChild(ssed.Get<Mac::Mac>().GetExtAddress(), Child::kInStateValid);
    VerifyOrQuit(child != nullptr);
    VerifyOrQuit(child->IsCslSynchronized());
    VerifyOrQuit(child->GetIndirectMessageCount() == 0);

    ClearAllBytes(context);
    context.mLeaderId = leader.GetId();
    context.mSsedId   = ssed.GetId();

    SuccessOrQuit(ssed.Get<Ip6::Icmp>().RegisterHandler(icmpHandler));
    nexus.SetRadioImpairmentHook(HandleRadioFrame, &context);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Send frame X and lose the ack of its CSL transmission");

    context.mDropAcks = true;
    leader.SendEchoRequest(ssed.Get<Mle::Mle>().GetMeshLocalEid(), kIdentifierX, kPayloadSizeX);

    for (uint32_t time = 0; (time < 2 * kCslPeriodMs) && !context.mIsLastFrameValid; time++)
    {
        nexus.AdvanceTime(1);
    }

    VerifyOrQuit(context.mIsLastFrameValid);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: Lose the acks after data polls, until the Leader drops frame X");

    for (uint8_t i = 0; i < DataPollHandler::kMaxPollTriggeredTxAttempts; i++)
    {
        VerifyOrQuit(child->GetIndirectMessageCount() == 1);
        SuccessOrQuit(ssed.Get<DataPollSender>().SendDataPoll());
        nexus.AdvanceTime(kPollInterval);
    }

    VerifyOrQuit(child->GetIndirectMessageCount() == 0);
    VerifyOrQuit(child->GetCslTxAttempts() == 0);
    VerifyOrQuit(context.mIsLastFrameValid);
    sequenceNumX  = context.mLastSequenceNum;
    frameCounterX = context.mLastFrameCounter;

    Log("---------------------------------------------------------------------------------------");
    Log("Step 4: Send frame Y over %s and verify that it is not a retransmission of X",
        (aTxTrigger == kCsl) ? "CSL" : "a data poll");

    context.mDropAcks         = false;
    context.mIsLastFrameValid = false;

    leader.SendEchoRequest(ssed.Get<Mle::Mle>().GetMeshLocalEid(), kIdentifierY, kPayloadSizeY);

    if (aTxTrigger == kDataPoll)
    {
        SuccessOrQuit(ssed.Get<DataPollSender>().SendDataPoll());
    }

    nexus.AdvanceTime(2 * kCslPeriodMs);

    Log("  Y received %u time(s), queued %u", context.mEchoYCount, child->GetIndirectMessageCount());

    VerifyOrQuit(context.mIsLastFrameValid);
    VerifyOrQuit(context.mLastSequenceNum != sequenceNumX);
    VerifyOrQuit(context.mLastFrameCounter != frameCounterX);
    VerifyOrQuit(context.mEchoYCount == 1);
    VerifyOrQuit(child->GetIndirectMessageCount() == 0);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestIndirectTxAttemptsReset(ot::Nexus::kDataPoll);
    ot::Nexus::TestIndirectTxAttemptsReset(ot::Nexus::kCsl);
    printf("All tests passed\n");
    return 0;
}
