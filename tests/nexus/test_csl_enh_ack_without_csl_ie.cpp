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

#include "mac_frame.h"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormNetworkTime  = 13 * 1000;
static constexpr uint32_t kAttachAsSsedTime = 20 * 1000;
static constexpr uint32_t kCslSyncTime      = 5 * 1000;
static constexpr uint32_t kCslPeriodMs      = 500;
static constexpr uint16_t kCslPeriod        = kCslPeriodMs * 1000 / OT_US_PER_TEN_SYMBOLS;
static constexpr uint16_t kEchoPayloadSize  = 10;

// Records the frames transmitted by a given node.
class TxFrameRecorder : public Observer
{
public:
    TxFrameRecorder(void)
        : mNodeId(0)
    {
        Reset();
    }

    void SetNodeId(uint32_t aNodeId) { mNodeId = aNodeId; }

    void Reset(void)
    {
        mNumAcks               = 0;
        mNumAcksWithIe         = 0;
        mNumSecuredAcks        = 0;
        mNumFramesWithCslIe    = 0;
        mLastCslIePeriod       = 0;
        mLastFrameTimestamp    = 0;
        mLastSecCslIeTimestamp = 0;
    }

    void OnPacketEvent(const PacketEvent &aEvent) override
    {
        Mac::Frame            frame;
        Mac::Frame::ParseInfo frameInfo;
        const Mac::CslIe     *cslIe;

        VerifyOrExit(aEvent.mSenderId == mNodeId);

        ClearAllBytes(frame);
        frame.mPsdu   = const_cast<uint8_t *>(aEvent.mData);
        frame.mLength = aEvent.mLength;
        SuccessOrQuit(frameInfo.ParseFrom(frame, Mac::Frame::kParseFully));

        cslIe = frameInfo.Find<Mac::CslIe>();

        if (aEvent.mIsAck)
        {
            // Imm-ACKs are not counted.
            VerifyOrExit(frameInfo.mVersion == Mac::Frame::kVersion2015);

            mNumAcks++;
            mNumAcksWithIe += frameInfo.mIsIePresent ? 1 : 0;
            mNumSecuredAcks += frameInfo.mIsSecurityEnabled ? 1 : 0;
            ExitNow();
        }

        mLastFrameTimestamp = aEvent.mTimestampUs;

        VerifyOrExit(cslIe != nullptr);

        mNumFramesWithCslIe++;
        mLastCslIePeriod = cslIe->GetPeriod();

        if (frameInfo.mIsSecurityEnabled)
        {
            mLastSecCslIeTimestamp = aEvent.mTimestampUs;
        }

    exit:
        return;
    }

    void OnNodeStateChanged(Node *) override {}
    void OnLinkUpdate(uint32_t, uint32_t, bool) override {}
    void OnClearEvents(void) override {}
    void OnHeartbeat(uint64_t) override {}
    void DumpState(void) override {}
    bool IsConnected(void) const override { return true; }

    uint32_t mNodeId;
    uint16_t mNumAcks;
    uint16_t mNumAcksWithIe;
    uint16_t mNumSecuredAcks;
    uint16_t mNumFramesWithCslIe;
    uint16_t mLastCslIePeriod;
    uint64_t mLastFrameTimestamp;
    uint64_t mLastSecCslIeTimestamp;
};

void TestCslEnhAckWithoutCslIe(void)
{
    /**
     * Checks omitting the CSL IE from Enh-ACKs: a CSL receiver radio enabled with a CSL period, an invalid short
     * address and no extended address keeps populating the CSL IE in transmitted frames, but sends Enh-ACKs without
     * CSL IE. Such an Enh-ACK without any IE is not secured and is accepted by the CSL transmitter, while Enh-ACKs
     * from other nodes or with another IE (Enh-ACK Probing IE) stay secured.
     */

    TxFrameRecorder      ssedRecorder;
    TxFrameRecorder      leaderRecorder;
    Core                 nexus;
    Node                &leader = nexus.CreateNode();
    Node                &ssed   = nexus.CreateNode();
    Child               *child;
    LinkMetrics::Metrics metrics;

    leader.SetName("LEADER");
    ssed.SetName("SSED");

    ssedRecorder.SetNodeId(ssed.GetId());
    leaderRecorder.SetNodeId(leader.GetId());
    nexus.AddObserver(ssedRecorder);
    nexus.AddObserver(leaderRecorder);

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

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

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Verify the SSED Enh-ACKs contain a CSL IE and the Leader Enh-ACKs have no IE, all secured");

    ssedRecorder.Reset();
    leaderRecorder.Reset();
    nexus.SendAndVerifyEchoRequest(leader, ssed.Get<Mle::Mle>().GetMeshLocalEid(), kEchoPayloadSize, 64,
                                   2 * kCslPeriodMs);

    VerifyOrQuit(ssedRecorder.mNumAcks > 0);
    VerifyOrQuit(ssedRecorder.mNumAcksWithIe == ssedRecorder.mNumAcks);
    VerifyOrQuit(ssedRecorder.mNumSecuredAcks == ssedRecorder.mNumAcks);

    VerifyOrQuit(leaderRecorder.mNumAcks > 0);
    VerifyOrQuit(leaderRecorder.mNumAcksWithIe == 0);
    VerifyOrQuit(leaderRecorder.mNumSecuredAcks == leaderRecorder.mNumAcks);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: Enable CSL on the SSED radio omitting the CSL IE from Enh-ACKs");

    SuccessOrQuit(otPlatRadioEnableCsl(&ssed.GetInstance(), kCslPeriod, Mac::kShortAddrInvalid, nullptr));
    VerifyOrQuit(ssed.mRadio.mRadioContext.mCslPeriod == kCslPeriod);
    VerifyOrQuit(otMacFrameIsCslIeOmittedFromEnhAck(&ssed.mRadio.mRadioContext));

    // A CSL peer short address without extended address is rejected.
    VerifyOrQuit(otPlatRadioEnableCsl(&ssed.GetInstance(), kCslPeriod, ssed.Get<Mle::Mle>().GetParent().GetRloc16(),
                                      nullptr) == kErrorFailed);
    VerifyOrQuit(ssed.mRadio.mRadioContext.mCslShortAddress == Mac::kShortAddrInvalid);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 4: Verify the SSED Enh-ACKs have no IE and are not secured, and TX frames still have CSL IE");

    ssedRecorder.Reset();
    leaderRecorder.Reset();
    nexus.SendAndVerifyEchoRequest(leader, ssed.Get<Mle::Mle>().GetMeshLocalEid(), kEchoPayloadSize, 64,
                                   2 * kCslPeriodMs);

    VerifyOrQuit(ssedRecorder.mNumAcks > 0);
    VerifyOrQuit(ssedRecorder.mNumAcksWithIe == 0);
    VerifyOrQuit(ssedRecorder.mNumSecuredAcks == 0);

    VerifyOrQuit(leaderRecorder.mNumAcks > 0);
    VerifyOrQuit(leaderRecorder.mNumSecuredAcks == leaderRecorder.mNumAcks);

    VerifyOrQuit(ssedRecorder.mNumFramesWithCslIe > 0);
    VerifyOrQuit(ssedRecorder.mLastCslIePeriod == kCslPeriod);
    VerifyOrQuit(child->IsCslSynchronized());

    // The TX SFD timestamp is set on the transmitted frame, and the
    // CSL transmitter uses it as RX timestamp of the CSL IE frame.
    VerifyOrQuit(ssedRecorder.mLastFrameTimestamp != 0);
    VerifyOrQuit(ssed.mRadio.mTxFrame.mInfo.mTxInfo.mTimestamp == ssedRecorder.mLastFrameTimestamp);
    VerifyOrQuit(child->GetLastRxTimestamp() == ssedRecorder.mLastSecCslIeTimestamp);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 5: Register Enh-ACK Probing on the SSED and verify its Enh-ACKs have an IE and are secured");

    ClearAllBytes(metrics);
    metrics.mLinkMargin = true;

    SuccessOrQuit(leader.Get<LinkMetrics::Initiator>().SendMgmtRequestEnhAckProbing(
        ssed.Get<ThreadNetif>().GetLinkLocalAddress(), LinkMetrics::kEnhAckRegister, &metrics));
    nexus.AdvanceTime(4 * kCslPeriodMs);

    ssedRecorder.Reset();
    nexus.SendAndVerifyEchoRequest(leader, ssed.Get<Mle::Mle>().GetMeshLocalEid(), kEchoPayloadSize, 64,
                                   2 * kCslPeriodMs);

    VerifyOrQuit(ssedRecorder.mNumAcks > 0);
    VerifyOrQuit(ssedRecorder.mNumAcksWithIe == ssedRecorder.mNumAcks);
    VerifyOrQuit(ssedRecorder.mNumSecuredAcks == ssedRecorder.mNumAcks);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestCslEnhAckWithoutCslIe();
    printf("All tests passed\n");
    return 0;
}
