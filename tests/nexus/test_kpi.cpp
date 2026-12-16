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

#include <cmath>
#include <stdio.h>
#include <vector>

#include <openthread/platform/radio.h>

#include "platform/nexus_core.hpp"
#include "platform/nexus_kpi.hpp"
#include "platform/nexus_node.hpp"
#include "platform/nexus_observer.hpp"
#include "platform/nexus_radio_model.hpp"

namespace ot {
namespace Nexus {

static constexpr double kEpsilon = 1e-9;

static bool ApproxEqual(double aFirst, double aSecond, double aTolerance = kEpsilon)
{
    return std::abs(aFirst - aSecond) <= aTolerance;
}

static void VerifyTotalsMatchPerNodeSum(const KpiSummary &aSummary)
{
    NodeKpi expected;

    for (const auto &entry : aSummary.mNodes)
    {
        const NodeKpi &kpi = entry.second;

        expected.mTxFrames += kpi.mTxFrames;
        expected.mTxBytes += kpi.mTxBytes;
        expected.mTxAirtimeUs += kpi.mTxAirtimeUs;
        expected.mTxAcked += kpi.mTxAcked;
        expected.mTxNoAck += kpi.mTxNoAck;
        expected.mTxCcaFail += kpi.mTxCcaFail;
        expected.mRxOk += kpi.mRxOk;
        expected.mRxFcsErr += kpi.mRxFcsErr;
        expected.mRxBytes += kpi.mRxBytes;
        expected.mMacDataFrames += kpi.mMacDataFrames;
        expected.mMacAckFrames += kpi.mMacAckFrames;
        expected.mMacCmdFrames += kpi.mMacCmdFrames;
        expected.mMacBeaconFrames += kpi.mMacBeaconFrames;
        expected.mRoleChanges += kpi.mRoleChanges;
    }

    VerifyOrQuit(aSummary.mTotal.mTxFrames == expected.mTxFrames);
    VerifyOrQuit(aSummary.mTotal.mTxBytes == expected.mTxBytes);
    VerifyOrQuit(aSummary.mTotal.mTxAirtimeUs == expected.mTxAirtimeUs);
    VerifyOrQuit(aSummary.mTotal.mTxAcked == expected.mTxAcked);
    VerifyOrQuit(aSummary.mTotal.mTxNoAck == expected.mTxNoAck);
    VerifyOrQuit(aSummary.mTotal.mTxCcaFail == expected.mTxCcaFail);
    VerifyOrQuit(aSummary.mTotal.mRxOk == expected.mRxOk);
    VerifyOrQuit(aSummary.mTotal.mRxFcsErr == expected.mRxFcsErr);
    VerifyOrQuit(aSummary.mTotal.mRxBytes == expected.mRxBytes);
    VerifyOrQuit(aSummary.mTotal.mMacDataFrames == expected.mMacDataFrames);
    VerifyOrQuit(aSummary.mTotal.mMacAckFrames == expected.mMacAckFrames);
    VerifyOrQuit(aSummary.mTotal.mMacCmdFrames == expected.mMacCmdFrames);
    VerifyOrQuit(aSummary.mTotal.mMacBeaconFrames == expected.mMacBeaconFrames);
    VerifyOrQuit(aSummary.mTotal.mRoleChanges == expected.mRoleChanges);
}

struct RecordedPacketEvent
{
    uint64_t             mTimestampUs;
    uint32_t             mSenderId;
    uint32_t             mDestinationId;
    uint8_t              mChannel;
    uint64_t             mDurationUs;
    int8_t               mTxPowerDbm;
    uint16_t             mLength;
    bool                 mIsAck;
    std::vector<uint8_t> mData;
};

class KpiTestObserver : public Observer
{
public:
    void OnNodeStateChanged(Node *aNode) override { OT_UNUSED_VARIABLE(aNode); }

    void OnNodeRemoved(uint32_t aNodeId) override
    {
        VerifyOrQuit(Core::Get().FindNodeById(aNodeId) == nullptr);
        mRemovedNodeIds.push_back(aNodeId);
    }

    void OnLinkUpdate(uint32_t aSrcId, uint32_t aDstId, bool aIsActive) override
    {
        OT_UNUSED_VARIABLE(aSrcId);
        OT_UNUSED_VARIABLE(aDstId);
        OT_UNUSED_VARIABLE(aIsActive);
    }

    void OnPacketEvent(const PacketEvent &aEvent) override
    {
        RecordedPacketEvent record;

        VerifyOrQuit(aEvent.mData != nullptr);
        VerifyOrQuit(aEvent.mLength > 0);

        record.mTimestampUs   = aEvent.mTimestampUs;
        record.mSenderId      = aEvent.mSenderId;
        record.mDestinationId = aEvent.mDestinationId;
        record.mChannel       = aEvent.mChannel;
        record.mDurationUs    = aEvent.mDurationUs;
        record.mTxPowerDbm    = aEvent.mTxPowerDbm;
        record.mLength        = aEvent.mLength;
        record.mIsAck         = aEvent.mIsAck;
        record.mData.assign(aEvent.mData, aEvent.mData + aEvent.mLength);

        mPacketEvents.push_back(std::move(record));
    }

    void OnClearEvents(void) override
    {
        mClearEventsCount++;
        mPacketEvents.clear();
        mRemovedNodeIds.clear();
    }

    void OnHeartbeat(uint64_t aTimestampUs) override { OT_UNUSED_VARIABLE(aTimestampUs); }
    void DumpState(void) override {}
    bool IsConnected(void) const override { return true; }

    std::vector<RecordedPacketEvent> mPacketEvents;
    std::vector<uint32_t>            mRemovedNodeIds;
    uint32_t                         mClearEventsCount = 0;
};

static void EnableTrelMdnsIfNeeded(Node &aNode)
{
#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    SuccessOrQuit(aNode.Get<Dns::Multicast::Core>().SetEnabled(true, 1));
#else
    OT_UNUSED_VARIABLE(aNode);
#endif
}

static void TestKpiTrackerUnit(void)
{
    static const uint8_t kBeaconPsdu[4] = {0x00, 0x80, 0x00, 0x00};
    static const uint8_t kDataPsdu[127] = {0x61, 0x88, 0x02};
    static const uint8_t kAckPsdu[5]    = {0x02, 0x00, 0x02, 0x00, 0x00};
    static const uint8_t kCmdPsdu[7]    = {0x63, 0x88, 0x03, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t kReserved4[5]  = {0x04, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t kReserved5[5]  = {0x05, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t kReserved6[5]  = {0x06, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t kReserved7[5]  = {0x07, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t kShortPsdu[3]  = {0x01, 0x00, 0x00};

    KpiTracker     tracker;
    KpiSummary     summary;
    const NodeKpi *kpi1;
    const NodeKpi *kpi2;

    printf("---------------------------------------------------------------------------------------\n");
    printf("TestKpiTrackerUnit\n");

    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(kBeaconPsdu, sizeof(kBeaconPsdu)) == MacFrameType::kBeacon);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(kDataPsdu, sizeof(kDataPsdu)) == MacFrameType::kData);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(kAckPsdu, sizeof(kAckPsdu)) == MacFrameType::kAck);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(kCmdPsdu, sizeof(kCmdPsdu)) == MacFrameType::kCommand);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(kReserved4, sizeof(kReserved4)) == MacFrameType::kUnknown);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(kReserved5, sizeof(kReserved5)) == MacFrameType::kUnknown);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(kReserved6, sizeof(kReserved6)) == MacFrameType::kUnknown);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(kReserved7, sizeof(kReserved7)) == MacFrameType::kUnknown);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(kShortPsdu, sizeof(kShortPsdu)) == MacFrameType::kUnknown);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(kDataPsdu, 0) == MacFrameType::kUnknown);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(kDataPsdu, 128) == MacFrameType::kUnknown);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(nullptr, 10) == MacFrameType::kUnknown);

    VerifyOrQuit(tracker.GetNodeKpi(0) == nullptr);
    summary = tracker.GetSummary(0);
    VerifyOrQuit(summary.mSimDurationUs == 0);
    VerifyOrQuit(summary.mChannelUtilizationRatio == 0.0);
    VerifyOrQuit(summary.mNodes.empty());
    VerifyOrQuit(summary.mTotal.mTxFrames == 0);

    summary = tracker.GetSummary(1000000);
    VerifyOrQuit(summary.mSimDurationUs == 1000000);
    VerifyOrQuit(summary.mChannelUtilizationRatio == 0.0);

    tracker.RecordTxStart(1, 50, 1792, MacFrameType::kData);
    tracker.RecordTxStart(1, 20, 832, MacFrameType::kCommand);
    tracker.RecordTxStart(1, 30, 1152, MacFrameType::kBeacon);
    tracker.RecordTxStart(1, 10, 512, MacFrameType::kUnknown);
    tracker.RecordTxStart(2, 5, 352, MacFrameType::kAck);

    tracker.RecordTxOutcome(1, true, true, false);
    tracker.RecordTxOutcome(1, true, false, false);
    tracker.RecordTxOutcome(1, true, true, true);
    tracker.RecordTxOutcome(1, false, false, false);
    tracker.RecordTxOutcome(1, false, true, false);
    tracker.RecordTxOutcome(42, false, false, false);
    tracker.RecordTxOutcome(42, false, true, false);
    VerifyOrQuit(tracker.GetNodeKpi(42) == nullptr);

    tracker.RecordRxOutcome(1, 5, true);
    tracker.RecordRxOutcome(2, 50, true);
    tracker.RecordRxOutcome(2, 50, false);

    tracker.RecordRoleObservation(1, OT_DEVICE_ROLE_DISABLED);
    tracker.RecordRoleObservation(1, OT_DEVICE_ROLE_DISABLED);
    tracker.RecordRoleObservation(1, OT_DEVICE_ROLE_DETACHED);
    tracker.RecordRoleObservation(1, OT_DEVICE_ROLE_DETACHED);
    tracker.RecordRoleObservation(1, OT_DEVICE_ROLE_LEADER);

    tracker.RecordRoleObservation(3, OT_DEVICE_ROLE_DISABLED);
    tracker.RecordRoleObservation(3, OT_DEVICE_ROLE_DISABLED);
    VerifyOrQuit(tracker.GetNodeKpi(3) == nullptr);

    kpi1 = tracker.GetNodeKpi(1);
    kpi2 = tracker.GetNodeKpi(2);
    VerifyOrQuit(kpi1 != nullptr);
    VerifyOrQuit(kpi2 != nullptr);
    VerifyOrQuit(tracker.GetNodeKpi(99) == nullptr);

    VerifyOrQuit(kpi1->mTxFrames == 4);
    VerifyOrQuit(kpi1->mTxBytes == 110);
    VerifyOrQuit(kpi1->mTxAirtimeUs == 4288);
    VerifyOrQuit(kpi1->mTxAcked == 1);
    VerifyOrQuit(kpi1->mTxNoAck == 1);
    VerifyOrQuit(kpi1->mTxCcaFail == 1);
    VerifyOrQuit(kpi1->mRxOk == 1);
    VerifyOrQuit(kpi1->mRxFcsErr == 0);
    VerifyOrQuit(kpi1->mRxBytes == 5);
    VerifyOrQuit(kpi1->mMacDataFrames == 1);
    VerifyOrQuit(kpi1->mMacAckFrames == 0);
    VerifyOrQuit(kpi1->mMacCmdFrames == 1);
    VerifyOrQuit(kpi1->mMacBeaconFrames == 1);
    VerifyOrQuit(kpi1->mRoleChanges == 2);

    VerifyOrQuit(kpi2->mTxFrames == 1);
    VerifyOrQuit(kpi2->mTxBytes == 5);
    VerifyOrQuit(kpi2->mTxAirtimeUs == 352);
    VerifyOrQuit(kpi2->mRxOk == 1);
    VerifyOrQuit(kpi2->mRxFcsErr == 1);
    VerifyOrQuit(kpi2->mRxBytes == 50);
    VerifyOrQuit(kpi2->mMacAckFrames == 1);
    VerifyOrQuit(kpi2->mRoleChanges == 0);

    summary = tracker.GetSummary(0);
    VerifyOrQuit(summary.mSimDurationUs == 0);
    VerifyOrQuit(summary.mChannelUtilizationRatio == 0.0);
    VerifyOrQuit(summary.mNodes.size() == 2);
    VerifyTotalsMatchPerNodeSum(summary);

    summary = tracker.GetSummary(46400);
    VerifyOrQuit(summary.mSimDurationUs == 46400);
    VerifyOrQuit(summary.mTotal.mTxAirtimeUs == 4640);
    VerifyOrQuit(ApproxEqual(summary.mChannelUtilizationRatio, 0.1));
    VerifyTotalsMatchPerNodeSum(summary);

    tracker.Reset();
    VerifyOrQuit(tracker.GetNodeKpi(1) == nullptr);
    VerifyOrQuit(tracker.GetNodeKpi(2) == nullptr);
    summary = tracker.GetSummary(1000);
    VerifyOrQuit(summary.mNodes.empty());
    VerifyOrQuit(summary.mTotal.mTxFrames == 0);
    VerifyOrQuit(summary.mChannelUtilizationRatio == 0.0);

    tracker.RecordRoleObservation(1, OT_DEVICE_ROLE_LEADER);
    VerifyOrQuit(tracker.GetNodeKpi(1) == nullptr);
}

static void TestObserverLifecycleAndRoles(void)
{
    static constexpr uint32_t kFormTime   = 13 * 1000;
    static constexpr uint32_t kAttachTime = 10 * 1000;

    Core            nexus;
    KpiTestObserver observer;
    uint32_t        leaderId;
    uint32_t        childId;
    uint64_t        childRolesBeforePowerCycle;
    const NodeKpi  *leaderKpi;
    const NodeKpi  *childKpi;
    KpiSummary      summary;

    Log("---------------------------------------------------------------------------------------");
    Log("TestObserverLifecycleAndRoles");

    {
        Node &leader = nexus.CreateNode();
        Node &child  = nexus.CreateNode();

        leaderId = leader.GetId();
        childId  = child.GetId();

        leader.SetPosition(0.0f, 0.0f, 0.0f);
        child.SetPosition(10.0f, 0.0f, 0.0f);

        EnableTrelMdnsIfNeeded(leader);
        EnableTrelMdnsIfNeeded(child);

        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(leaderId) == nullptr);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(childId) == nullptr);

        nexus.AdvanceTime(0);

        leader.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        child.Join(leader, Node::kAsMed);
        nexus.AdvanceTime(kAttachTime);
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

        leaderKpi = nexus.GetKpiTracker().GetNodeKpi(leaderId);
        childKpi  = nexus.GetKpiTracker().GetNodeKpi(childId);
        VerifyOrQuit((leaderKpi != nullptr) && (leaderKpi->mRoleChanges >= 2));
        VerifyOrQuit((childKpi != nullptr) && (childKpi->mRoleChanges >= 2));

        childRolesBeforePowerCycle = childKpi->mRoleChanges;
        SuccessOrQuit(nexus.SetNodePowered(childId, false));
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(childId)->mRoleChanges == childRolesBeforePowerCycle);

        SuccessOrQuit(nexus.SetNodePowered(childId, true));
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(childId)->mRoleChanges == childRolesBeforePowerCycle + 1);

        nexus.AddObserver(observer);

        VerifyOrQuit(nexus.RemoveNode(999) == kErrorNotFound);
        VerifyOrQuit(observer.mRemovedNodeIds.empty());

        SuccessOrQuit(nexus.RemoveNode(childId));
        VerifyOrQuit(observer.mRemovedNodeIds.size() == 1);
        VerifyOrQuit(observer.mRemovedNodeIds[0] == childId);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(childId) != nullptr);
    }

    nexus.Reset();
    summary = nexus.GetKpiSummary();
    VerifyOrQuit(summary.mSimDurationUs == 0);
    VerifyOrQuit(summary.mChannelUtilizationRatio == 0.0);
    VerifyOrQuit(summary.mNodes.empty());
    VerifyOrQuit(summary.mTotal.mTxFrames == 0);
    VerifyOrQuit(summary.mTotal.mRoleChanges == 0);
    VerifyOrQuit(observer.mClearEventsCount == 1);

    nexus.RemoveObserver(observer);
}

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
static void SetupRawRadioNode(Node &aNode, Mac::PanId aPanId, Mac::ShortAddress aShortAddr, uint8_t aChannel)
{
    aNode.Get<Mac::Mac>().SetEnabled(false);
    SuccessOrQuit(otPlatRadioEnable(&aNode.GetInstance()));
    otPlatRadioSetPanId(&aNode.GetInstance(), aPanId);
    otPlatRadioSetShortAddress(&aNode.GetInstance(), aShortAddr);
    SuccessOrQuit(otPlatRadioReceive(&aNode.GetInstance(), aChannel));
}

static void PrepareScheduledDataFrame(Node               &aNode,
                                      uint8_t             aChannel,
                                      Mac::PanId          aPanId,
                                      Mac::ShortAddress   aSrcAddr,
                                      Mac::ShortAddress   aDstAddr,
                                      bool                aAckRequest,
                                      bool                aCsmaCaEnabled,
                                      uint16_t            aPayloadLen,
                                      Mac::Frame::Version aVersion = Mac::Frame::kVersion2006)
{
    Mac::TxFrame                &txFrame = aNode.Get<ot::Radio::Radio>().GetScheduledTxFrame();
    Mac::TxFrame::BuildInfo      buildInfo;
    Mac::TxFrame::PayloadBuilder payloadBuilder;
    Mac::TxFrame::ParseInfo      frameInfo;

    buildInfo.mType    = Mac::Frame::kTypeData;
    buildInfo.mVersion = aVersion;
    buildInfo.mAddrs.mSource.SetShort(aSrcAddr);
    buildInfo.mAddrs.mDestination.SetShort(aDstAddr);
    buildInfo.mPanIds.SetBothSourceDestination(aPanId);

    txFrame.PrepareHeaders(buildInfo, payloadBuilder);
    for (uint16_t i = 0; i < aPayloadLen; i++)
    {
        SuccessOrQuit(payloadBuilder.AppendUint8(0x5a));
    }
    txFrame.FinishPayload(payloadBuilder);
    txFrame.SetAckRequest(aAckRequest);

    SuccessOrQuit(frameInfo.ParseFrom(txFrame, Mac::Frame::kParseAddrFields));
    frameInfo.WriteSequenceNum(1);

    txFrame.SetChannel(aChannel);
    txFrame.SetCsmaCaEnabled(aCsmaCaEnabled);
    txFrame.SetIsHeaderUpdated(true);
    txFrame.SetIsSecurityProcessed(true);
}

static void TestInstantModeKpiAndObserver(void)
{
    static constexpr uint32_t kFormTime      = 13 * 1000;
    static constexpr uint32_t kAttachTime    = 10 * 1000;
    static constexpr int8_t   kLeaderTxPower = 4;
    static constexpr int8_t   kSedTxPower    = -2;

    Core            nexus;
    KpiTestObserver observer;
    uint32_t        leaderId;
    uint32_t        sedId;
    uint8_t         panChannel;
    KpiSummary      summary;
    const NodeKpi  *leaderKpi;
    const NodeKpi  *sedKpi;
    uint64_t        nonAckCount    = 0;
    uint64_t        ackCount       = 0;
    uint64_t        broadcastCount = 0;
    uint64_t        prevTs         = 0;

    Log("---------------------------------------------------------------------------------------");
    Log("TestInstantModeKpiAndObserver");

    VerifyOrQuit(!nexus.GetRadioModel().IsTimedMode());
    nexus.AddObserver(observer);

    {
        Node &leader = nexus.CreateNode();
        Node &sed    = nexus.CreateNode();

        leaderId = leader.GetId();
        sedId    = sed.GetId();

        leader.SetPosition(0.0f, 0.0f, 0.0f);
        sed.SetPosition(10.0f, 0.0f, 0.0f);

        SuccessOrQuit(otPlatRadioSetTransmitPower(&leader.GetInstance(), kLeaderTxPower));
        SuccessOrQuit(otPlatRadioSetTransmitPower(&sed.GetInstance(), kSedTxPower));

        nexus.AdvanceTime(0);

        leader.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        sed.Join(leader, Node::kAsSed);
        nexus.AdvanceTime(kAttachTime);
        VerifyOrQuit(sed.Get<Mle::Mle>().IsChild());

        SuccessOrQuit(sed.Get<DataPollSender>().SetExternalPollPeriod(200));

        nexus.SendAndVerifyEchoRequest(sed, leader.Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 1000);
        nexus.SendAndVerifyEchoRequest(leader, sed.Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 1000);

        panChannel = leader.Get<Mac::Mac>().GetPanChannel();
    }

    summary = nexus.GetKpiSummary();
    VerifyOrQuit(summary.mSimDurationUs == nexus.GetNowMicro64());
    VerifyOrQuit(summary.mSimDurationUs > 0);
    VerifyOrQuit(summary.mChannelUtilizationRatio > 0.0);
    VerifyOrQuit(ApproxEqual(summary.mChannelUtilizationRatio, static_cast<double>(summary.mTotal.mTxAirtimeUs) /
                                                                   static_cast<double>(summary.mSimDurationUs)));
    VerifyTotalsMatchPerNodeSum(summary);

    leaderKpi = nexus.GetKpiTracker().GetNodeKpi(leaderId);
    sedKpi    = nexus.GetKpiTracker().GetNodeKpi(sedId);
    VerifyOrQuit((leaderKpi != nullptr) && (sedKpi != nullptr));

    VerifyOrQuit((leaderKpi->mTxFrames > 0) && (sedKpi->mTxFrames > 0));
    VerifyOrQuit((leaderKpi->mTxBytes > 0) && (sedKpi->mTxBytes > 0));
    VerifyOrQuit((leaderKpi->mTxAirtimeUs > 0) && (sedKpi->mTxAirtimeUs > 0));
    VerifyOrQuit((leaderKpi->mTxAcked > 0) && (sedKpi->mTxAcked > 0));
    VerifyOrQuit((leaderKpi->mRxOk > 0) && (sedKpi->mRxOk > 0));
    VerifyOrQuit((leaderKpi->mRxBytes > 0) && (sedKpi->mRxBytes > 0));
    VerifyOrQuit((leaderKpi->mMacDataFrames > 0) && (sedKpi->mMacDataFrames > 0));
    VerifyOrQuit((leaderKpi->mMacAckFrames > 0) && (sedKpi->mMacAckFrames > 0));
    VerifyOrQuit(sedKpi->mMacCmdFrames > 0);
    VerifyOrQuit((leaderKpi->mRoleChanges >= 2) && (sedKpi->mRoleChanges >= 2));
    VerifyOrQuit(summary.mTotal.mTxCcaFail == 0);
    VerifyOrQuit(summary.mTotal.mRxFcsErr == 0);
    VerifyOrQuit(summary.mTotal.mTxFrames == observer.mPacketEvents.size());

    for (size_t i = 0; i < observer.mPacketEvents.size(); i++)
    {
        const RecordedPacketEvent &event         = observer.mPacketEvents[i];
        MacFrameType               frameType     = KpiTracker::ClassifyMacFrameType(event.mData.data(), event.mLength);
        int8_t                     expectedPower = (event.mSenderId == leaderId) ? kLeaderTxPower : kSedTxPower;

        VerifyOrQuit(event.mTimestampUs >= prevTs);
        VerifyOrQuit(event.mTimestampUs <= nexus.GetNowMicro64());
        prevTs = event.mTimestampUs;

        VerifyOrQuit((event.mSenderId == leaderId) || (event.mSenderId == sedId));
        VerifyOrQuit(event.mChannel == panChannel);
        VerifyOrQuit(event.mDurationUs == Radio::CalcFrameDurationUs(event.mLength));
        VerifyOrQuit(event.mTxPowerDbm == expectedPower);

        if (event.mIsAck)
        {
            VerifyOrQuit(i > 0);
            VerifyOrQuit(frameType == MacFrameType::kAck);
            VerifyOrQuit(!observer.mPacketEvents[i - 1].mIsAck);
            VerifyOrQuit(event.mSenderId == observer.mPacketEvents[i - 1].mDestinationId);
            VerifyOrQuit(event.mDestinationId == observer.mPacketEvents[i - 1].mSenderId);
            VerifyOrQuit(event.mChannel == observer.mPacketEvents[i - 1].mChannel);
            VerifyOrQuit(event.mTimestampUs == observer.mPacketEvents[i - 1].mTimestampUs);
            ackCount++;
        }
        else
        {
            VerifyOrQuit(frameType != MacFrameType::kAck);
            if (event.mDestinationId == 0xffff)
            {
                broadcastCount++;
            }
            nonAckCount++;
        }
    }

    VerifyOrQuit((nonAckCount > 0) && (ackCount > 0) && (broadcastCount > 0));
    VerifyOrQuit(ackCount == summary.mTotal.mMacAckFrames);

    nexus.Reset();
    summary = nexus.GetKpiSummary();
    VerifyOrQuit(summary.mNodes.empty());
    VerifyOrQuit(summary.mTotal.mTxFrames == 0);
    VerifyOrQuit(summary.mSimDurationUs == 0);
    VerifyOrQuit(summary.mChannelUtilizationRatio == 0.0);

    // Asymmetric instant-mode link where data reaches RX but ACK is out of range records mTxNoAck.
    {
        static constexpr uint8_t           kChannel = 11;
        static constexpr Mac::PanId        kPanId   = 0x2222;
        static constexpr Mac::ShortAddress kAddrA   = 0x2001;
        static constexpr Mac::ShortAddress kAddrB   = 0x2002;

        Node          &nodeA = nexus.CreateNode();
        Node          &nodeB = nexus.CreateNode();
        const NodeKpi *kpiA;
        const NodeKpi *kpiB;

        nodeA.SetPosition(0.0f, 0.0f, 0.0f);
        nodeB.SetPosition(10.0f, 0.0f, 0.0f);
        nodeA.SetRadioRange(100.0f);
        nodeB.SetRadioRange(5.0f);

        SetupRawRadioNode(nodeA, kPanId, kAddrA, kChannel);
        SetupRawRadioNode(nodeB, kPanId, kAddrB, kChannel);

        PrepareScheduledDataFrame(nodeA, kChannel, kPanId, kAddrA, kAddrB, true, false, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        kpiA = nexus.GetKpiTracker().GetNodeKpi(nodeA.GetId());
        kpiB = nexus.GetKpiTracker().GetNodeKpi(nodeB.GetId());
        VerifyOrQuit((kpiA != nullptr) && (kpiB != nullptr));
        VerifyOrQuit(kpiA->mTxFrames == 1);
        VerifyOrQuit(kpiA->mTxNoAck == 1);
        VerifyOrQuit(kpiA->mTxAcked == 0);
        VerifyOrQuit((kpiA->mRxOk == 0) && (kpiA->mRxFcsErr == 0));
        VerifyOrQuit((kpiB->mRxOk == 1) && (kpiB->mMacAckFrames == 1));
    }

    nexus.RemoveObserver(observer);
}

static RadioModel::Params MakeDeterministicTimedParams(void)
{
    RadioModel::Params params = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);

    params.mShadowFadingSigmaDb  = 0.0;
    params.mTimeFadingSigmaMaxDb = 0.0;

    return params;
}

static void TestTimedModeAckAndObserver(void)
{
    static constexpr uint8_t           kChannel    = 11;
    static constexpr Mac::PanId        kPanId      = 0x1234;
    static constexpr Mac::ShortAddress kAddrA      = 0x1001;
    static constexpr Mac::ShortAddress kAddrB      = 0x1002;
    static constexpr int8_t            kNodeATxPwr = 5;
    static constexpr int8_t            kNodeBTxPwr = -3;

    Core            nexus;
    KpiTestObserver observer;
    Node           &nodeA = nexus.CreateNode();
    Node           &nodeB = nexus.CreateNode();
    uint64_t        startUs;
    uint16_t        dataLen1;
    uint16_t        dataLen2;
    uint64_t        dataDur1;
    uint64_t        dataDur2;
    uint16_t        immAckLen;
    uint16_t        enhAckLen;
    const NodeKpi  *kpiA;
    const NodeKpi  *kpiB;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTimedModeAckAndObserver");

    nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());
    nexus.AddObserver(observer);

    nodeA.SetPosition(0.0f, 0.0f, 0.0f);
    nodeB.SetPosition(20.0f, 0.0f, 0.0f);

    SetupRawRadioNode(nodeA, kPanId, kAddrA, kChannel);
    SetupRawRadioNode(nodeB, kPanId, kAddrB, kChannel);
    SuccessOrQuit(otPlatRadioSetTransmitPower(&nodeA.GetInstance(), kNodeATxPwr));
    SuccessOrQuit(otPlatRadioSetTransmitPower(&nodeB.GetInstance(), kNodeBTxPwr));

    PrepareScheduledDataFrame(nodeA, kChannel, kPanId, kAddrA, kAddrB, true, false, 30, Mac::Frame::kVersion2006);
    dataLen1 = nodeA.mRadio.mScheduledTxFrame.GetLength();
    dataDur1 = Radio::CalcFrameDurationUs(dataLen1);
    startUs  = nexus.GetNowMicro64() + 100;
    SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
    nexus.AdvanceTime(10);

    VerifyOrQuit(observer.mPacketEvents.size() == 2);
    VerifyOrQuit(!observer.mPacketEvents[0].mIsAck);
    VerifyOrQuit(observer.mPacketEvents[0].mTimestampUs == startUs);
    VerifyOrQuit(observer.mPacketEvents[0].mSenderId == nodeA.GetId());
    VerifyOrQuit(observer.mPacketEvents[0].mDestinationId == nodeB.GetId());
    VerifyOrQuit(observer.mPacketEvents[0].mChannel == kChannel);
    VerifyOrQuit(observer.mPacketEvents[0].mDurationUs == dataDur1);
    VerifyOrQuit(observer.mPacketEvents[0].mTxPowerDbm == kNodeATxPwr);
    VerifyOrQuit(observer.mPacketEvents[0].mLength == dataLen1);

    immAckLen = observer.mPacketEvents[1].mLength;
    VerifyOrQuit(observer.mPacketEvents[1].mIsAck);
    VerifyOrQuit(observer.mPacketEvents[1].mTimestampUs == startUs + dataDur1 + Radio::kAckTurnaroundUs);
    VerifyOrQuit(observer.mPacketEvents[1].mSenderId == nodeB.GetId());
    VerifyOrQuit(observer.mPacketEvents[1].mDestinationId == nodeA.GetId());
    VerifyOrQuit(observer.mPacketEvents[1].mChannel == kChannel);
    VerifyOrQuit(observer.mPacketEvents[1].mDurationUs == Radio::CalcFrameDurationUs(immAckLen));
    VerifyOrQuit(observer.mPacketEvents[1].mTxPowerDbm == kNodeBTxPwr);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(observer.mPacketEvents[1].mData.data(), immAckLen) ==
                 MacFrameType::kAck);

    PrepareScheduledDataFrame(nodeA, kChannel, kPanId, kAddrA, kAddrB, true, false, 24, Mac::Frame::kVersion2015);
    dataLen2 = nodeA.mRadio.mScheduledTxFrame.GetLength();
    dataDur2 = Radio::CalcFrameDurationUs(dataLen2);
    startUs  = nexus.GetNowMicro64() + 100;
    SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
    nexus.AdvanceTime(10);

    VerifyOrQuit(observer.mPacketEvents.size() == 4);
    enhAckLen = observer.mPacketEvents[3].mLength;
    VerifyOrQuit(observer.mPacketEvents[3].mIsAck);
    VerifyOrQuit(observer.mPacketEvents[3].mTimestampUs == startUs + dataDur2 + Radio::kAckTurnaroundUs);
    VerifyOrQuit(observer.mPacketEvents[3].mSenderId == nodeB.GetId());
    VerifyOrQuit(observer.mPacketEvents[3].mDestinationId == nodeA.GetId());
    VerifyOrQuit(observer.mPacketEvents[3].mDurationUs == Radio::CalcFrameDurationUs(enhAckLen));
    VerifyOrQuit(observer.mPacketEvents[3].mTxPowerDbm == kNodeBTxPwr);
    VerifyOrQuit(KpiTracker::ClassifyMacFrameType(observer.mPacketEvents[3].mData.data(), enhAckLen) ==
                 MacFrameType::kAck);

    kpiA = nexus.GetKpiTracker().GetNodeKpi(nodeA.GetId());
    kpiB = nexus.GetKpiTracker().GetNodeKpi(nodeB.GetId());
    VerifyOrQuit((kpiA != nullptr) && (kpiB != nullptr));

    VerifyOrQuit(kpiA->mTxFrames == 2);
    VerifyOrQuit(kpiA->mMacDataFrames == 2);
    VerifyOrQuit(kpiA->mTxBytes == static_cast<uint64_t>(dataLen1) + dataLen2);
    VerifyOrQuit(kpiA->mTxAirtimeUs == dataDur1 + dataDur2);
    VerifyOrQuit(kpiA->mTxAcked == 2);
    VerifyOrQuit(kpiA->mTxNoAck == 0);
    VerifyOrQuit(kpiA->mTxCcaFail == 0);
    VerifyOrQuit(kpiA->mRxOk == 2);
    VerifyOrQuit(kpiA->mRxBytes == static_cast<uint64_t>(immAckLen) + enhAckLen);
    VerifyOrQuit(kpiA->mRxFcsErr == 0);

    VerifyOrQuit(kpiB->mTxFrames == 2);
    VerifyOrQuit(kpiB->mMacAckFrames == 2);
    VerifyOrQuit(kpiB->mTxBytes == static_cast<uint64_t>(immAckLen) + enhAckLen);
    VerifyOrQuit(kpiB->mTxAirtimeUs == Radio::CalcFrameDurationUs(immAckLen) + Radio::CalcFrameDurationUs(enhAckLen));
    VerifyOrQuit(kpiB->mRxOk == 2);
    VerifyOrQuit(kpiB->mRxBytes == static_cast<uint64_t>(dataLen1) + dataLen2);
    VerifyOrQuit(kpiB->mRxFcsErr == 0);

    VerifyTotalsMatchPerNodeSum(nexus.GetKpiSummary());
    nexus.RemoveObserver(observer);
}

static void TestTimedModeCcaAndNoAck(void)
{
    static constexpr uint8_t           kChannel = 11;
    static constexpr Mac::PanId        kPanId   = 0x1234;
    static constexpr Mac::ShortAddress kAddrA   = 0x1001;
    static constexpr Mac::ShortAddress kAddrB   = 0x1002;
    static constexpr Mac::ShortAddress kAddrFar = 0x1004;

    printf("---------------------------------------------------------------------------------------\n");
    printf("TestTimedModeCcaAndNoAck\n");

    {
        Core           nexus;
        Node          &nodeA = nexus.CreateNode();
        Node          &nodeB = nexus.CreateNode();
        uint64_t       startUs;
        const NodeKpi *kpiB;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        nodeA.SetPosition(0.0f, 0.0f, 0.0f);
        nodeB.SetPosition(30.0f, 0.0f, 0.0f);

        SetupRawRadioNode(nodeA, kPanId, kAddrA, kChannel);
        SetupRawRadioNode(nodeB, kPanId, kAddrB, kChannel);

        startUs = nexus.GetNowMicro64() + 200;
        PrepareScheduledDataFrame(nodeA, kChannel, kPanId, kAddrA, 0x9999, false, false, 100);
        PrepareScheduledDataFrame(nodeB, kChannel, kPanId, kAddrB, kAddrA, true, true, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeB.GetInstance(), startUs + 200));

        nexus.AdvanceTime(10);

        kpiB = nexus.GetKpiTracker().GetNodeKpi(nodeB.GetId());
        VerifyOrQuit(kpiB != nullptr);
        VerifyOrQuit(kpiB->mTxCcaFail == 1);
        VerifyOrQuit(kpiB->mTxFrames == 0);
        VerifyOrQuit(kpiB->mTxAcked == 0);
        VerifyOrQuit(kpiB->mTxNoAck == 0);
    }

    {
        Core               nexus;
        Node              &txNode  = nexus.CreateNode();
        Node              &farNode = nexus.CreateNode();
        RadioModel::Params params  = MakeDeterministicTimedParams();
        const NodeKpi     *txKpi;
        const NodeKpi     *farKpi;

        params.mIsDiscLimit = true;
        nexus.GetRadioModel().SetParams(params);

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        txNode.SetRadioRange(50.0f);
        farNode.SetPosition(200.0f, 0.0f, 0.0f);

        SetupRawRadioNode(txNode, kPanId, kAddrA, kChannel);
        SetupRawRadioNode(farNode, kPanId, kAddrFar, kChannel);

        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kAddrA, kAddrFar, true, false, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(10);

        txKpi  = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId());
        farKpi = nexus.GetKpiTracker().GetNodeKpi(farNode.GetId());
        VerifyOrQuit(txKpi != nullptr);
        VerifyOrQuit(txKpi->mTxFrames == 1);
        VerifyOrQuit(txKpi->mTxNoAck == 1);
        VerifyOrQuit(txKpi->mTxAcked == 0);
        VerifyOrQuit((farKpi == nullptr) || ((farKpi->mRxOk == 0) && (farKpi->mRxFcsErr == 0)));

        farNode.SetPosition(10.0f, 0.0f, 0.0f);
        SuccessOrQuit(nexus.SetNodePowered(farNode.GetId(), false));

        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kAddrA, kAddrFar, true, false, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(10);

        VerifyOrQuit(txKpi->mTxFrames == 2);
        VerifyOrQuit(txKpi->mTxNoAck == 2);
        VerifyOrQuit(txKpi->mTxAcked == 0);
        farKpi = nexus.GetKpiTracker().GetNodeKpi(farNode.GetId());
        VerifyOrQuit((farKpi == nullptr) || ((farKpi->mRxOk == 0) && (farKpi->mRxFcsErr == 0)));
    }
}

static void TestTimedModeCollisionsAndHalfDuplex(void)
{
    static constexpr uint8_t           kChannel = 11;
    static constexpr Mac::PanId        kPanId   = 0x1234;
    static constexpr Mac::ShortAddress kAddrA   = 0x1001;
    static constexpr Mac::ShortAddress kAddrB   = 0x1002;
    static constexpr Mac::ShortAddress kAddrC   = 0x1003;
    static constexpr Mac::ShortAddress kAddrFar = 0x1004;

    printf("---------------------------------------------------------------------------------------\n");
    printf("TestTimedModeCollisionsAndHalfDuplex\n");

    {
        Core           nexus;
        Node          &txA     = nexus.CreateNode();
        Node          &rxC     = nexus.CreateNode();
        Node          &txB     = nexus.CreateNode();
        Node          &farRx   = nexus.CreateNode();
        RadioModel    &model   = nexus.GetRadioModel();
        int16_t        outRssi = 0;
        bool           fcsErr  = false;
        uint64_t       startUs;
        const NodeKpi *rxCKpi;
        const NodeKpi *farKpi;

        {
            RadioModel::Params params = MakeDeterministicTimedParams();

            params.mIsDiscLimit = true;
            model.SetParams(params);
        }

        txA.SetPosition(-150.0f, 0.0f, 0.0f);
        txA.SetRadioRange(300.0f);
        rxC.SetPosition(0.0f, 0.0f, 0.0f);
        txB.SetPosition(50.0f, 0.0f, 0.0f);
        txB.SetRadioRange(300.0f);
        farRx.SetPosition(500.0f, 0.0f, 0.0f);

        SetupRawRadioNode(txA, kPanId, kAddrA, kChannel);
        SetupRawRadioNode(rxC, kPanId, kAddrC, kChannel);
        SetupRawRadioNode(txB, kPanId, kAddrB, kChannel);
        SetupRawRadioNode(farRx, kPanId, kAddrFar, kChannel);
        otPlatRadioSetPromiscuous(&farRx.GetInstance(), true);

        model.BeginTx(txA.GetId(), kChannel, 0);
        VerifyOrQuit(model.EvaluateRxSuccess(txA, rxC, kChannel, 60, outRssi, nexus, &fcsErr));
        VerifyOrQuit(!fcsErr);

        VerifyOrQuit(!model.EvaluateRxSuccess(txA, farRx, kChannel, 60, outRssi, nexus, &fcsErr));
        VerifyOrQuit(!fcsErr);

        model.BeginTx(rxC.GetId(), kChannel, 0);
        VerifyOrQuit(!model.EvaluateRxSuccess(txA, rxC, kChannel, 60, outRssi, nexus, &fcsErr));
        VerifyOrQuit(!fcsErr);
        model.EndTx(rxC.GetId(), kChannel);
        model.EndTx(txA.GetId(), kChannel);

        model.BeginTx(txA.GetId(), kChannel, 0);
        model.BeginTx(txB.GetId(), kChannel, 0);
        VerifyOrQuit(!model.EvaluateRxSuccess(txA, rxC, kChannel, 60, outRssi, nexus, &fcsErr));
        VerifyOrQuit(fcsErr);
        model.EndTx(txB.GetId(), kChannel);
        model.EndTx(txA.GetId(), kChannel);

        startUs = nexus.GetNowMicro64() + 200;
        PrepareScheduledDataFrame(txA, kChannel, kPanId, kAddrA, kAddrC, false, true, 80);
        PrepareScheduledDataFrame(txB, kChannel, kPanId, kAddrB, 0x9999, false, true, 80);
        SuccessOrQuit(otPlatRadioScheduleTx(&txA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&txB.GetInstance(), startUs + 200));

        nexus.AdvanceTime(15);

        rxCKpi = nexus.GetKpiTracker().GetNodeKpi(rxC.GetId());
        farKpi = nexus.GetKpiTracker().GetNodeKpi(farRx.GetId());
        VerifyOrQuit(rxCKpi != nullptr);
        VerifyOrQuit(rxCKpi->mRxFcsErr == 1);
        VerifyOrQuit(rxCKpi->mRxOk == 0);
        VerifyOrQuit(rxCKpi->mRxBytes == 0);
        VerifyOrQuit((farKpi == nullptr) || (farKpi->mRxFcsErr == 0));
    }

    {
        Core           nexus;
        Node          &txNode = nexus.CreateNode();
        Node          &rxNode = nexus.CreateNode();
        Node          &jammer = nexus.CreateNode();
        uint64_t       startUs;
        uint64_t       dataDurUs;
        const NodeKpi *txKpi;
        const NodeKpi *rxKpi;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        rxNode.SetPosition(30.0f, 0.0f, 0.0f);
        jammer.SetPosition(2.0f, 0.0f, 0.0f);

        SetupRawRadioNode(txNode, kPanId, kAddrA, kChannel);
        SetupRawRadioNode(rxNode, kPanId, kAddrB, kChannel);
        SetupRawRadioNode(jammer, kPanId, kAddrC, kChannel);
        SuccessOrQuit(otPlatRadioSetTransmitPower(&jammer.GetInstance(), 10));

        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kAddrA, kAddrB, true, false, 30);
        dataDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        PrepareScheduledDataFrame(jammer, kChannel, kPanId, kAddrC, 0x9999, false, false, 80);

        startUs = nexus.GetNowMicro64() + 100;
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&jammer.GetInstance(), startUs + dataDurUs + 50));

        nexus.AdvanceTime(15);

        txKpi = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId());
        rxKpi = nexus.GetKpiTracker().GetNodeKpi(rxNode.GetId());
        VerifyOrQuit((txKpi != nullptr) && (rxKpi != nullptr));

        VerifyOrQuit(rxKpi->mRxOk == 1);
        VerifyOrQuit(rxKpi->mMacAckFrames == 1);
        VerifyOrQuit(txKpi->mTxFrames == 1);
        VerifyOrQuit(txKpi->mTxNoAck == 1);
        VerifyOrQuit(txKpi->mTxAcked == 0);
        VerifyOrQuit(txKpi->mRxOk == 0);
        VerifyOrQuit(txKpi->mRxFcsErr == 1);
    }

    {
        Core           nexus;
        Node          &nodeA = nexus.CreateNode();
        Node          &nodeB = nexus.CreateNode();
        uint64_t       startUs;
        const NodeKpi *kpiA;
        const NodeKpi *kpiB;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        nodeA.SetPosition(0.0f, 0.0f, 0.0f);
        nodeB.SetPosition(10.0f, 0.0f, 0.0f);

        SetupRawRadioNode(nodeA, kPanId, kAddrA, kChannel);
        SetupRawRadioNode(nodeB, kPanId, kAddrB, kChannel);

        // Schedule with < kCcaDurationUs lead time to trigger kErrorAbort without transmitting.
        PrepareScheduledDataFrame(nodeA, kChannel, kPanId, kAddrA, kAddrB, true, true, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), nexus.GetNowMicro64() + 50));
        nexus.AdvanceTime(5);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(nodeA.GetId()) == nullptr);

        startUs = nexus.GetNowMicro64() + 100;
        PrepareScheduledDataFrame(nodeA, kChannel, kPanId, kAddrA, kAddrB, false, false, 80);
        PrepareScheduledDataFrame(nodeB, kChannel, kPanId, kAddrB, kAddrA, false, false, 80);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeB.GetInstance(), startUs + 500));

        nexus.AdvanceTime(15);

        kpiA = nexus.GetKpiTracker().GetNodeKpi(nodeA.GetId());
        kpiB = nexus.GetKpiTracker().GetNodeKpi(nodeB.GetId());
        VerifyOrQuit((kpiA != nullptr) && (kpiB != nullptr));
        VerifyOrQuit((kpiA->mRxOk == 0) && (kpiA->mRxFcsErr == 0));
        VerifyOrQuit((kpiB->mRxOk == 0) && (kpiB->mRxFcsErr == 0));
    }
}
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestKpiTrackerUnit();
    ot::Nexus::TestObserverLifecycleAndRoles();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    ot::Nexus::TestInstantModeKpiAndObserver();
    ot::Nexus::TestTimedModeAckAndObserver();
    ot::Nexus::TestTimedModeCcaAndNoAck();
    ot::Nexus::TestTimedModeCollisionsAndHalfDuplex();
#endif
    printf("All tests passed\n");
    return 0;
}
