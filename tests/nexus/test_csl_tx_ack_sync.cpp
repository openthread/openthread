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

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormNetworkTime  = 13 * 1000;
static constexpr uint32_t kAttachAsSsedTime = 20 * 1000;
static constexpr uint32_t kCslSyncTime      = 5 * 1000;
static constexpr uint32_t kIdleTime         = 3 * 1000;
static constexpr uint32_t kCslPeriodMs      = 500;
static constexpr uint16_t kCslPeriod        = kCslPeriodMs * 1000 / OT_US_PER_TEN_SYMBOLS;
static constexpr uint16_t kUdpPort          = 1234;

enum AckType : uint8_t
{
    kSecuredAckWithCslIe,
    kUnsecuredAckWithoutIe,
    kSecuredAckWithoutCslIe,
};

static const char *AckTypeToString(AckType aAckType)
{
    static const char *const kStrings[] = {
        "secured Enh-ACK with CSL IE",               // (0) kSecuredAckWithCslIe
        "unsecured Enh-ACK without IE",              // (1) kUnsecuredAckWithoutIe
        "secured Enh-ACK with Link Metrics IE only", // (2) kSecuredAckWithoutCslIe
    };

    return kStrings[aAckType];
}

struct AckTracker
{
    uint32_t mSsedId;
    uint32_t mLeaderId;
    bool     mRemoveSecurity;
    uint16_t mNumAcks;
    uint16_t mNumAcksWithCslIe;
    uint16_t mNumSecuredAcks;
};

static void HandleRadioFrame(const RadioPacketInfo &aInfo,
                             std::vector<uint8_t>  &aPsdu,
                             PacketAction          &aAction,
                             void                  *aContext)
{
    // Tracks the Enh-ACKs delivered from the SSED to the Leader. If
    // `mRemoveSecurity` is set, a secured IE-less Enh-ACK is replaced
    // by the equivalent unsecured IE-less Enh-ACK.

    AckTracker             &tracker = *static_cast<AckTracker *>(aContext);
    Radio::Frame            ack;
    Radio::Frame            unsecuredAck;
    Mac::RxFrame::ParseInfo ackInfo;
    Mac::TxFrame::ParseInfo unsecuredAckInfo;
    Mac::TxFrame::BuildInfo buildInfo;
    bool                    removeSecurity;

    OT_UNUSED_VARIABLE(aAction);

    VerifyOrExit(aInfo.mIsAck && (aInfo.mTxNodeId == tracker.mSsedId) && (aInfo.mRxNodeId == tracker.mLeaderId));

    memcpy(ack.mPsdu, aPsdu.data(), aPsdu.size());
    ack.mLength = static_cast<uint16_t>(aPsdu.size());

    SuccessOrQuit(ackInfo.ParseFrom(ack, Mac::Frame::kParseFully));
    VerifyOrQuit(ackInfo.mType == Mac::Frame::kTypeAck);
    VerifyOrQuit(ackInfo.mVersion == Mac::Frame::kVersion2015);

    tracker.mNumAcks++;

    if (ackInfo.Has<Mac::CslIe>())
    {
        tracker.mNumAcksWithCslIe++;
    }

    removeSecurity = tracker.mRemoveSecurity && ackInfo.mIsSecurityEnabled && !ackInfo.mIsIePresent;

    if (ackInfo.mIsSecurityEnabled && !removeSecurity)
    {
        tracker.mNumSecuredAcks++;
    }

    VerifyOrExit(removeSecurity);

    buildInfo.mType               = Mac::Frame::kTypeAck;
    buildInfo.mVersion            = Mac::Frame::kVersion2015;
    buildInfo.mAddrs.mDestination = ackInfo.mAddrs.mDestination;
    buildInfo.mPanIds             = ackInfo.mPanIds;

    unsecuredAck.PrepareHeadersWithEmptyPayload(buildInfo);
    unsecuredAck.SetFramePending(ackInfo.mIsFramePending);
    SuccessOrQuit(unsecuredAckInfo.ParseFrom(unsecuredAck, Mac::Frame::kParseFully));
    unsecuredAckInfo.WriteSequenceNum(ackInfo.mSequenceNum);
    unsecuredAck.UpdateFcs();

    aPsdu.assign(unsecuredAck.GetPsdu(), unsecuredAck.GetPsdu() + unsecuredAck.GetLength());

exit:
    return;
}

static void SendUdpMessage(Node &aNode, const Ip6::Address &aDestination)
{
    static const uint8_t kPayload[] = {0x01, 0x02, 0x03, 0x04};

    OwnedPtr<Message> message;
    Ip6::MessageInfo  messageInfo;

    SuccessOrQuit(aNode.Get<Ip6::Udp>().NewMessage(message));
    SuccessOrQuit(message->AppendBytes(kPayload, sizeof(kPayload)));

    messageInfo.SetPeerAddr(aDestination);
    messageInfo.SetPeerPort(kUdpPort);

    SuccessOrQuit(aNode.Get<Ip6::Udp>().SendDatagram(message.PassOwnership(), messageInfo));
}

static void TestCslTxAck(Core &aNexus, Node &aLeader, Node &aSsed, AckType aAckType)
{
    Child     *child;
    AckTracker tracker;
    TimeMilli  lastHeard;
    TimeMilli  cslLastHeard;
    uint16_t   cslPhase;
    uint64_t   lastRxTimestamp;
    uint32_t   ssedTxTotal;
    uint32_t   ssedRxSuccess;

    Log("---------------------------------------------------------------------------------------");
    Log("CSL transmission acknowledged by %s", AckTypeToString(aAckType));

    child = aLeader.Get<ChildTable>().FindChild(aSsed.Get<Mac::Mac>().GetExtAddress(), Child::kInStateValid);
    VerifyOrQuit(child != nullptr);
    VerifyOrQuit(child->IsCslSynchronized());

    if (aAckType != kSecuredAckWithCslIe)
    {
        // Clear the CSL peer in the SSED radio so it no longer
        // includes a CSL IE in its Enh-ACKs.

        aSsed.mRadio.mRadioContext.mCslShortAddress = Mac::kShortAddrInvalid;
        AsCoreType(&aSsed.mRadio.mRadioContext.mCslExtAddress).Clear();
    }

    if (aAckType == kSecuredAckWithoutCslIe)
    {
        // Enable Enh-ACK based Link Metrics probing so the SSED
        // Enh-ACKs carry a Link Metrics IE (and are secured).

        LinkMetrics::Metrics metrics;

        metrics.Clear();
        metrics.mLqi = true;

        SuccessOrQuit(aLeader.Get<LinkMetrics::Initiator>().SendMgmtRequestEnhAckProbing(
            aSsed.Get<ThreadNetif>().GetLinkLocalAddress(), LinkMetrics::kEnhAckRegister, &metrics));
    }

    aNexus.AdvanceTime(kIdleTime);

    tracker.mSsedId           = aSsed.GetId();
    tracker.mLeaderId         = aLeader.GetId();
    tracker.mRemoveSecurity   = (aAckType == kUnsecuredAckWithoutIe);
    tracker.mNumAcks          = 0;
    tracker.mNumAcksWithCslIe = 0;
    tracker.mNumSecuredAcks   = 0;
    aNexus.SetRadioImpairmentHook(HandleRadioFrame, &tracker);

    lastHeard       = child->GetLastHeard();
    cslLastHeard    = child->GetCslLastHeard();
    cslPhase        = child->GetCslPhase();
    lastRxTimestamp = child->GetLastRxTimestamp();
    ssedTxTotal     = aSsed.Get<Mac::Mac>().GetCounters().mTxTotal;
    ssedRxSuccess   = aSsed.Get<MeshForwarder>().GetCounters().mRxSuccess;

    SendUdpMessage(aLeader, aSsed.Get<Mle::Mle>().GetMeshLocalEid());
    aNexus.AdvanceTime(2 * kCslPeriodMs);

    VerifyOrQuit(child->GetIndirectMessageCount() == 0);
    VerifyOrQuit(aSsed.Get<MeshForwarder>().GetCounters().mRxSuccess > ssedRxSuccess);

    // The SSED only sent ACKs, so any update on the Leader is from
    // processing the Enh-ACK of the CSL transmission.
    VerifyOrQuit(aSsed.Get<Mac::Mac>().GetCounters().mTxTotal == ssedTxTotal);

    aNexus.SetRadioImpairmentHook(nullptr);
    VerifyOrQuit(tracker.mNumAcks > 0);
    VerifyOrQuit(tracker.mNumAcksWithCslIe == ((aAckType == kSecuredAckWithCslIe) ? tracker.mNumAcks : 0));
    VerifyOrQuit(tracker.mNumSecuredAcks == ((aAckType == kUnsecuredAckWithoutIe) ? 0 : tracker.mNumAcks));

    VerifyOrQuit(child->IsCslSynchronized());
    VerifyOrQuit(child->GetCslPeriod() == kCslPeriod);
    VerifyOrQuit(child->GetCslLastHeard() > cslLastHeard);

    switch (aAckType)
    {
    case kSecuredAckWithCslIe:
        VerifyOrQuit(child->GetLastRxTimestamp() != lastRxTimestamp);
        VerifyOrQuit(child->GetLastHeard() > lastHeard);
        break;

    case kUnsecuredAckWithoutIe:
        VerifyOrQuit(child->GetCslPhase() == cslPhase);
        VerifyOrQuit(child->GetLastRxTimestamp() == lastRxTimestamp);
        VerifyOrQuit(child->GetLastHeard() == lastHeard);
        break;

    case kSecuredAckWithoutCslIe:
        VerifyOrQuit(child->GetCslPhase() == cslPhase);
        VerifyOrQuit(child->GetLastRxTimestamp() == lastRxTimestamp);
        VerifyOrQuit(child->GetLastHeard() > lastHeard);
        break;
    }
}

void TestCslTxAckSync(void)
{
    /**
     * Checks how a CSL Transmitter (Leader) handles the Enh-ACK of an acknowledged CSL transmission to a SSED.
     *
     * - Any Enh-ACK refreshes the CSL synchronization time.
     * - Only an Enh-ACK with CSL IE updates the CSL phase and timestamp.
     * - A MAC-secured Enh-ACK refreshes the child's last heard time (keep-alive), an unsecured one does not.
     */

    Core   nexus;
    Node  &leader = nexus.CreateNode();
    Node  &ssed   = nexus.CreateNode();
    Child *child;

    leader.SetName("LEADER");
    ssed.SetName("SSED");

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    Log("---------------------------------------------------------------------------------------");
    Log("Form network, attach SSED and enable CSL (period %lu ms)", ToUlong(kCslPeriodMs));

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

    TestCslTxAck(nexus, leader, ssed, kSecuredAckWithCslIe);
    TestCslTxAck(nexus, leader, ssed, kUnsecuredAckWithoutIe);
    TestCslTxAck(nexus, leader, ssed, kSecuredAckWithoutCslIe);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestCslTxAckSync();
    printf("All tests passed\n");
    return 0;
}
