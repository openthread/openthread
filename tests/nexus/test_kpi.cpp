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
#include <string>
#include <vector>

#include <openthread/platform/radio.h>

#include "common/numeric_limits.hpp"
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

static void TestNodeCounterDeltaUnit(void)
{
    NodeCounterSnapshot                     before;
    NodeCounterSnapshot                     after;
    NodeCounterDelta                        delta;
    NodeCounterDelta                        underflowDelta;
    NodeCounterDelta                        satA;
    NodeCounterDelta                        satB;
    NodeCounterDelta                        sameNodeA;
    NodeCounterDelta                        sameNodeB;
    NodeCounterDelta                        diffNode;
    std::map<uint32_t, NodeCounterSnapshot> beforeMap;
    std::map<uint32_t, NodeCounterSnapshot> afterMap;
    NodeCounterSummary                      summary;
    NodeCounterSummary                      accumulated;
    const NodeCounterDelta                 *nodeDelta;
    std::string                             formatted;

    printf("---------------------------------------------------------------------------------------\n");
    printf("TestNodeCounterDeltaUnit\n");

    before.mNodeId                                     = 7;
    before.mBufferInfo.mTotalBuffers                   = 65;
    before.mBufferInfo.mFreeBuffers                    = 60;
    before.mBufferInfo.mMaxUsedBuffers                 = 5;
    before.mIpCounters.mTxSuccess                      = 10;
    before.mIpCounters.mRxSuccess                      = 20;
    before.mIpCounters.mTxFailure                      = 1;
    before.mIpCounters.mRxFailure                      = 2;
    before.mMleCounters.mDisabledRole                  = 1;
    before.mMleCounters.mDetachedRole                  = 2;
    before.mMleCounters.mChildRole                     = 3;
    before.mMleCounters.mRouterRole                    = 4;
    before.mMleCounters.mLeaderRole                    = 5;
    before.mMleCounters.mAttachAttempts                = 6;
    before.mMleCounters.mPartitionIdChanges            = 7;
    before.mMleCounters.mBetterPartitionAttachAttempts = 8;
    before.mMleCounters.mBetterParentAttachAttempts    = 9;
    before.mMleCounters.mDisabledTime                  = 100;
    before.mMleCounters.mDetachedTime                  = 200;
    before.mMleCounters.mChildTime                     = 300;
    before.mMleCounters.mRouterTime                    = 400;
    before.mMleCounters.mLeaderTime                    = 500;
    before.mMleCounters.mTrackedTime                   = 1500;
    before.mMleCounters.mParentChanges                 = 2;

    after                                             = before;
    after.mBufferInfo.mFreeBuffers                    = 52;
    after.mBufferInfo.mMaxUsedBuffers                 = 19;
    after.mIpCounters.mTxSuccess                      = 55;
    after.mIpCounters.mRxSuccess                      = 80;
    after.mIpCounters.mTxFailure                      = 4;
    after.mIpCounters.mRxFailure                      = 7;
    after.mMleCounters.mDisabledRole                  = 2;
    after.mMleCounters.mDetachedRole                  = 5;
    after.mMleCounters.mChildRole                     = 7;
    after.mMleCounters.mRouterRole                    = 9;
    after.mMleCounters.mLeaderRole                    = 11;
    after.mMleCounters.mAttachAttempts                = 13;
    after.mMleCounters.mPartitionIdChanges            = 15;
    after.mMleCounters.mBetterPartitionAttachAttempts = 17;
    after.mMleCounters.mBetterParentAttachAttempts    = 19;
    after.mMleCounters.mDisabledTime                  = 150;
    after.mMleCounters.mDetachedTime                  = 350;
    after.mMleCounters.mChildTime                     = 550;
    after.mMleCounters.mRouterTime                    = 750;
    after.mMleCounters.mLeaderTime                    = 950;
    after.mMleCounters.mTrackedTime                   = 2750;
    after.mMleCounters.mParentChanges                 = 5;

    delta = NodeCounterDelta::Compute(before, after);
    VerifyOrQuit(delta.mNodeId == 7);
    VerifyOrQuit(delta.mTotalBuffers == 65);
    VerifyOrQuit(delta.mFreeBuffers == 52);
    VerifyOrQuit(delta.mPeakUsedBuffers == 19);
    VerifyOrQuit(delta.mIpCounters.mTxSuccess == 45);
    VerifyOrQuit(delta.mIpCounters.mRxSuccess == 60);
    VerifyOrQuit(delta.mIpCounters.mTxFailure == 3);
    VerifyOrQuit(delta.mIpCounters.mRxFailure == 5);
    VerifyOrQuit(delta.mMleCounters.mDisabledRole == 1);
    VerifyOrQuit(delta.mMleCounters.mDetachedRole == 3);
    VerifyOrQuit(delta.mMleCounters.mChildRole == 4);
    VerifyOrQuit(delta.mMleCounters.mRouterRole == 5);
    VerifyOrQuit(delta.mMleCounters.mLeaderRole == 6);
    VerifyOrQuit(delta.mMleCounters.mAttachAttempts == 7);
    VerifyOrQuit(delta.mMleCounters.mPartitionIdChanges == 8);
    VerifyOrQuit(delta.mMleCounters.mBetterPartitionAttachAttempts == 9);
    VerifyOrQuit(delta.mMleCounters.mBetterParentAttachAttempts == 10);
    VerifyOrQuit(delta.mMleCounters.mDisabledTime == 50);
    VerifyOrQuit(delta.mMleCounters.mDetachedTime == 150);
    VerifyOrQuit(delta.mMleCounters.mChildTime == 250);
    VerifyOrQuit(delta.mMleCounters.mRouterTime == 350);
    VerifyOrQuit(delta.mMleCounters.mLeaderTime == 450);
    VerifyOrQuit(delta.mMleCounters.mTrackedTime == 1250);
    VerifyOrQuit(delta.mMleCounters.mParentChanges == 3);
    VerifyOrQuit(delta.mMleRoleChanges == 19);

    underflowDelta = NodeCounterDelta::Compute(after, before);
    VerifyOrQuit(underflowDelta.mNodeId == 7);
    VerifyOrQuit(underflowDelta.mTotalBuffers == 65);
    VerifyOrQuit(underflowDelta.mFreeBuffers == 60);
    VerifyOrQuit(underflowDelta.mPeakUsedBuffers == 5);
    VerifyOrQuit(underflowDelta.mIpCounters.mTxSuccess == 0);
    VerifyOrQuit(underflowDelta.mIpCounters.mRxSuccess == 0);
    VerifyOrQuit(underflowDelta.mIpCounters.mTxFailure == 0);
    VerifyOrQuit(underflowDelta.mIpCounters.mRxFailure == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mDisabledRole == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mDetachedRole == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mChildRole == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mRouterRole == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mLeaderRole == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mAttachAttempts == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mPartitionIdChanges == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mBetterPartitionAttachAttempts == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mBetterParentAttachAttempts == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mDisabledTime == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mDetachedTime == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mChildTime == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mRouterTime == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mLeaderTime == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mTrackedTime == 0);
    VerifyOrQuit(underflowDelta.mMleCounters.mParentChanges == 0);
    VerifyOrQuit(underflowDelta.mMleRoleChanges == 0);

    {
        NodeCounterSnapshot otherNode = after;

        otherNode.mNodeId = 8;
        VerifyOrQuit(NodeCounterDelta::Compute(before, otherNode).mNodeId == kInvalidNodeId);
    }

    satA.mPeakUsedBuffers            = 12;
    satA.mIpCounters.mTxSuccess      = NumericLimits<uint32_t>::kMax - 2;
    satA.mIpCounters.mRxSuccess      = NumericLimits<uint32_t>::kMax - 1;
    satA.mIpCounters.mTxFailure      = NumericLimits<uint32_t>::kMax;
    satA.mIpCounters.mRxFailure      = 5;
    satA.mMleCounters.mChildRole     = NumericLimits<uint16_t>::kMax - 1;
    satA.mMleCounters.mParentChanges = NumericLimits<uint16_t>::kMax - 2;
    satA.mMleCounters.mTrackedTime   = NumericLimits<uint64_t>::kMax - 3;
    satA.mMleRoleChanges             = NumericLimits<uint64_t>::kMax - 4;

    satB.mPeakUsedBuffers            = 25;
    satB.mIpCounters.mTxSuccess      = 10;
    satB.mIpCounters.mRxSuccess      = 10;
    satB.mIpCounters.mTxFailure      = 10;
    satB.mIpCounters.mRxFailure      = 7;
    satB.mMleCounters.mChildRole     = 5;
    satB.mMleCounters.mParentChanges = 5;
    satB.mMleCounters.mTrackedTime   = 10;
    satB.mMleRoleChanges             = 10;

    satA.Accumulate(satB);
    VerifyOrQuit(satA.mNodeId == kInvalidNodeId);
    VerifyOrQuit(satA.mTotalBuffers == NodeCounterSnapshot::kUnknownBufferCount);
    VerifyOrQuit(satA.mFreeBuffers == NodeCounterSnapshot::kUnknownBufferCount);
    VerifyOrQuit(satA.mPeakUsedBuffers == 25);
    VerifyOrQuit(satA.mIpCounters.mTxSuccess == NumericLimits<uint32_t>::kMax);
    VerifyOrQuit(satA.mIpCounters.mRxSuccess == NumericLimits<uint32_t>::kMax);
    VerifyOrQuit(satA.mIpCounters.mTxFailure == NumericLimits<uint32_t>::kMax);
    VerifyOrQuit(satA.mIpCounters.mRxFailure == 12);
    VerifyOrQuit(satA.mMleCounters.mChildRole == NumericLimits<uint16_t>::kMax);
    VerifyOrQuit(satA.mMleCounters.mParentChanges == NumericLimits<uint16_t>::kMax);
    VerifyOrQuit(satA.mMleCounters.mTrackedTime == NumericLimits<uint64_t>::kMax);
    VerifyOrQuit(satA.mMleRoleChanges == NumericLimits<uint64_t>::kMax);

    sameNodeA                  = delta;
    sameNodeB                  = delta;
    sameNodeB.mFreeBuffers     = 40;
    sameNodeB.mPeakUsedBuffers = 11;
    sameNodeA.Accumulate(sameNodeB);
    VerifyOrQuit(sameNodeA.mNodeId == 7);
    VerifyOrQuit(sameNodeA.mTotalBuffers == 65);
    VerifyOrQuit(sameNodeA.mFreeBuffers == 40);
    VerifyOrQuit(sameNodeA.mPeakUsedBuffers == 19);
    VerifyOrQuit(sameNodeA.mIpCounters.mTxSuccess == 90);

    diffNode         = delta;
    diffNode.mNodeId = 9;
    sameNodeA.Accumulate(diffNode);
    VerifyOrQuit(sameNodeA.mNodeId == kInvalidNodeId);
    VerifyOrQuit(sameNodeA.mTotalBuffers == NodeCounterSnapshot::kUnknownBufferCount);
    VerifyOrQuit(sameNodeA.mFreeBuffers == NodeCounterSnapshot::kUnknownBufferCount);

    formatted = delta.FormatSummary();
    VerifyOrQuit(formatted.find("node=7: buf(peak=19 free=52/65)") == 0);
    VerifyOrQuit(formatted.find("ip6(tx=45 rx=60 tx_fail=3 rx_fail=5)") != std::string::npos);
    VerifyOrQuit(formatted.find("mle(role_chg=19 dis=1 det=3 child=4 rtr=5 ldr=6 parent_chg=3)") != std::string::npos);

    formatted = sameNodeA.FormatSummary();
    VerifyOrQuit(formatted.find("total: buf(peak=19) ") == 0);
    VerifyOrQuit(formatted.find("free=") == std::string::npos);

    formatted = delta.FormatSummary("bulk_1hop");
    VerifyOrQuit(formatted.find("bulk_1hop: ") == 0);

    beforeMap[7] = before;
    afterMap[7]  = after;

    {
        NodeCounterSnapshot newNode;

        newNode.mNodeId                     = 12;
        newNode.mBufferInfo.mTotalBuffers   = NodeCounterSnapshot::kUnknownBufferCount;
        newNode.mBufferInfo.mFreeBuffers    = NodeCounterSnapshot::kUnknownBufferCount;
        newNode.mBufferInfo.mMaxUsedBuffers = 24;
        newNode.mIpCounters.mTxSuccess      = 5;
        newNode.mIpCounters.mRxSuccess      = 6;
        newNode.mMleCounters.mChildRole     = 1;
        newNode.mMleCounters.mParentChanges = 1;
        afterMap[12]                        = newNode;
    }

    summary = NodeCounterSummary::Compute(beforeMap, afterMap);
    VerifyOrQuit(summary.mNodes.size() == 2);
    VerifyOrQuit(summary.GetNodeDelta(99) == nullptr);

    nodeDelta = summary.GetNodeDelta(7);
    VerifyOrQuit((nodeDelta != nullptr) && (nodeDelta->mIpCounters.mTxSuccess == 45));
    nodeDelta = summary.GetNodeDelta(12);
    VerifyOrQuit((nodeDelta != nullptr) && (nodeDelta->mIpCounters.mTxSuccess == 5) &&
                 (nodeDelta->mPeakUsedBuffers == 24));

    VerifyOrQuit(summary.mTotal.mNodeId == kInvalidNodeId);
    VerifyOrQuit(summary.mTotal.mPeakUsedBuffers == 24);
    VerifyOrQuit(summary.mTotal.mIpCounters.mTxSuccess == 50);
    VerifyOrQuit(summary.mTotal.mIpCounters.mRxSuccess == 66);
    VerifyOrQuit(summary.mTotal.mMleRoleChanges == 20);
    VerifyOrQuit(summary.mTotal.mMleCounters.mParentChanges == 4);

    accumulated.Accumulate(summary);
    accumulated.Accumulate(summary);
    VerifyOrQuit(accumulated.mNodes.size() == 2);
    VerifyOrQuit(accumulated.GetNodeDelta(7)->mIpCounters.mTxSuccess == 90);
    VerifyOrQuit(accumulated.GetNodeDelta(12)->mIpCounters.mTxSuccess == 10);
    VerifyOrQuit(accumulated.mTotal.mIpCounters.mTxSuccess == 100);
    VerifyOrQuit(accumulated.mTotal.mPeakUsedBuffers == 24);
}

static void TestNodeCounterSnapshotLive(void)
{
    static constexpr uint32_t kFormTime            = 13 * 1000;
    static constexpr uint32_t kAttachToRouterTime  = 30 * 1000;
    static constexpr uint32_t kAttachAsChildTime   = 10 * 1000;
    static constexpr uint32_t kCoapCacheExpireTime = 260 * 1000;
    static constexpr uint16_t kProbeCount          = 4;

    Core nexus;

    Log("---------------------------------------------------------------------------------------");
    Log("TestNodeCounterSnapshotLive");

    {
        Node               &node = nexus.CreateNode();
        MessageQueue        queue;
        NodeCounterSnapshot snap0;
        NodeCounterSnapshot snap1;
        NodeCounterSnapshot snap2;
        NodeCounterSnapshot snap3;
        NodeCounterDelta    delta;

        nexus.AdvanceTime(0);

        VerifyOrQuit(NodeCounterSnapshot::HasDrainedBuffers(node, false));
        VerifyOrQuit(NodeCounterSnapshot::GetCurrentUsedBuffers(node) == 0);

        NodeCounterSnapshot::ResetPeakBuffers(node);
        snap0 = NodeCounterSnapshot::Capture(node);
        VerifyOrQuit(snap0.mNodeId == node.GetId());
        VerifyOrQuit(snap0.GetPeakUsedBuffers() == 0);

        for (uint16_t i = 0; i < kProbeCount; i++)
        {
            OwnedPtr<Message> message;

            SuccessOrQuit(node.Get<MessagePool>().Allocate(Message::kTypeOther, message));
            queue.Enqueue(*message.Release());
        }

        snap1 = NodeCounterSnapshot::Capture(node);
        VerifyOrQuit(snap1.GetPeakUsedBuffers() == kProbeCount);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(snap1.mBufferInfo.mTotalBuffers == OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);
        VerifyOrQuit(snap1.mBufferInfo.mFreeBuffers == snap1.mBufferInfo.mTotalBuffers - kProbeCount);
        VerifyOrQuit(NodeCounterSnapshot::GetCurrentUsedBuffers(node) == kProbeCount);
#endif

        for (uint16_t i = 0; i < 2; i++)
        {
            Message *head = queue.GetHead();

            VerifyOrQuit(head != nullptr);
            queue.DequeueAndFree(*head);
        }

        snap2 = NodeCounterSnapshot::Capture(node);
        VerifyOrQuit(snap2.GetPeakUsedBuffers() == kProbeCount);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(snap2.mBufferInfo.mFreeBuffers == snap2.mBufferInfo.mTotalBuffers - (kProbeCount - 2));
        VerifyOrQuit(NodeCounterSnapshot::GetCurrentUsedBuffers(node) == kProbeCount - 2);
        VerifyOrQuit(!NodeCounterSnapshot::HasDrainedBuffers(node, false));
        VerifyOrQuit(NodeCounterSnapshot::Capture(node).GetPeakUsedBuffers() == kProbeCount);
#endif

        queue.DequeueAndFreeAll();

        snap3 = NodeCounterSnapshot::Capture(node);
        VerifyOrQuit(snap3.GetPeakUsedBuffers() == kProbeCount);

        delta = NodeCounterDelta::Compute(snap0, snap3);
        VerifyOrQuit(delta.mPeakUsedBuffers == kProbeCount);

        VerifyOrQuit(NodeCounterSnapshot::HasDrainedBuffers(node, false));
        VerifyOrQuit(NodeCounterSnapshot::GetCurrentUsedBuffers(node) == 0);

        NodeCounterSnapshot::ResetPeakBuffers(node);
        VerifyOrQuit(NodeCounterSnapshot::Capture(node).GetPeakUsedBuffers() == 0);

        {
            OwnedPtr<Message> message;

            SuccessOrQuit(node.Get<MessagePool>().Allocate(Message::kTypeOther, message));
            VerifyOrQuit(!NodeCounterSnapshot::HasDrainedBuffers(node, false));
            VerifyOrQuit(NodeCounterSnapshot::GetCurrentUsedBuffers(node) == 1);
            message.Free();
        }

        VerifyOrQuit(NodeCounterSnapshot::HasDrainedBuffers(node, false));
        VerifyOrQuit(NodeCounterSnapshot::GetCurrentUsedBuffers(node) == 0);
    }

    nexus.Reset();

    {
        Node                                   &leader = nexus.CreateNode();
        Node                                   &router = nexus.CreateNode();
        Node                                   &child  = nexus.CreateNode();
        std::vector<Node *>                     nodes  = {&leader, &router, &child};
        std::map<uint32_t, NodeCounterSnapshot> beforeJoin;
        std::map<uint32_t, NodeCounterSnapshot> afterJoin;
        std::map<uint32_t, NodeCounterSnapshot> beforeTraffic;
        std::map<uint32_t, NodeCounterSnapshot> afterTraffic;
        NodeCounterSummary                      joinSummary;
        NodeCounterSummary                      trafficSummary;
        const NodeCounterDelta                 *leaderDelta;
        const NodeCounterDelta                 *routerDelta;
        const NodeCounterDelta                 *childDelta;

        leader.SetPosition(0.0f, 0.0f, 0.0f);
        router.SetPosition(20.0f, 0.0f, 0.0f);
        child.SetPosition(40.0f, 0.0f, 0.0f);

        EnableTrelMdnsIfNeeded(leader);
        EnableTrelMdnsIfNeeded(router);
        EnableTrelMdnsIfNeeded(child);

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
        AllowLinkBetween(leader, router);
        AllowLinkBetween(router, child);
#endif

        beforeJoin = NodeCounterSnapshot::Capture({&leader, nullptr, &router, &child});
        VerifyOrQuit(beforeJoin.size() == 3);

        nexus.AdvanceTime(0);

        leader.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        router.Get<Mle::Mle>().SetRouterSelectionJitter(1);
        router.Join(leader, Node::kAsFtd);
        nexus.AdvanceTime(kAttachToRouterTime);
        VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

        child.Join(leader, Node::kAsMed);
        nexus.AdvanceTime(kAttachAsChildTime);
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

        afterJoin   = NodeCounterSnapshot::Capture(nodes);
        joinSummary = NodeCounterSummary::Compute(beforeJoin, afterJoin);

        leaderDelta = joinSummary.GetNodeDelta(leader.GetId());
        routerDelta = joinSummary.GetNodeDelta(router.GetId());
        childDelta  = joinSummary.GetNodeDelta(child.GetId());
        VerifyOrQuit((leaderDelta != nullptr) && (routerDelta != nullptr) && (childDelta != nullptr));

        VerifyOrQuit(leaderDelta->mMleCounters.mDetachedRole >= 1);
        VerifyOrQuit(leaderDelta->mMleCounters.mLeaderRole >= 1);
        VerifyOrQuit(leaderDelta->mMleRoleChanges >= 2);
        VerifyOrQuit(leaderDelta->mMleCounters.mTrackedTime > 0);

        VerifyOrQuit(routerDelta->mMleCounters.mRouterRole >= 1);
        VerifyOrQuit(routerDelta->mMleRoleChanges >= 2);

        VerifyOrQuit(childDelta->mMleCounters.mChildRole >= 1);
        VerifyOrQuit(childDelta->mMleRoleChanges >= 2);

        VerifyOrQuit(joinSummary.mTotal.mMleRoleChanges ==
                     leaderDelta->mMleRoleChanges + routerDelta->mMleRoleChanges + childDelta->mMleRoleChanges);
        VerifyOrQuit(!joinSummary.mTotal.FormatSummary("join").empty());

        nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 2000);
        nexus.SendAndVerifyEchoRequest(leader, child.Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 2000);

        NodeCounterSnapshot::ResetPeakBuffers(nodes);
        beforeTraffic = NodeCounterSnapshot::Capture(nodes);

        nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid(), 32, 64, 2000);
        nexus.SendAndVerifyEchoRequest(leader, child.Get<Mle::Mle>().GetMeshLocalEid(), 32, 64, 2000);

        afterTraffic   = NodeCounterSnapshot::Capture(nodes);
        trafficSummary = NodeCounterSummary::Compute(beforeTraffic, afterTraffic);

        leaderDelta = trafficSummary.GetNodeDelta(leader.GetId());
        childDelta  = trafficSummary.GetNodeDelta(child.GetId());
        VerifyOrQuit((leaderDelta != nullptr) && (childDelta != nullptr));

        VerifyOrQuit(leaderDelta->mIpCounters.mTxSuccess > 0);
        VerifyOrQuit(leaderDelta->mIpCounters.mRxSuccess > 0);
        VerifyOrQuit(leaderDelta->mIpCounters.mTxFailure == 0);
        VerifyOrQuit(leaderDelta->mIpCounters.mRxFailure == 0);
        VerifyOrQuit(childDelta->mIpCounters.mTxSuccess > 0);
        VerifyOrQuit(childDelta->mIpCounters.mRxSuccess > 0);
        VerifyOrQuit(childDelta->mIpCounters.mTxFailure == 0);
        VerifyOrQuit(childDelta->mIpCounters.mRxFailure == 0);
        VerifyOrQuit(trafficSummary.mTotal.mMleRoleChanges == 0);
        VerifyOrQuit(trafficSummary.mTotal.mMleCounters.mParentChanges == 0);
        VerifyOrQuit(trafficSummary.mTotal.mPeakUsedBuffers > 0);

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
        {
            NodeCounterSnapshot beforeParentChange;
            NodeCounterSnapshot afterParentChange;
            NodeCounterDelta    parentDelta;
            NodeCounterSnapshot beforeTxFail;
            NodeCounterSnapshot afterTxFail;
            NodeCounterDelta    txFailDelta;

            VerifyOrQuit(child.Get<Mle::Mle>().GetParent().GetRloc16() == router.Get<Mle::Mle>().GetRloc16());

            beforeParentChange = NodeCounterSnapshot::Capture(child);
            UnallowLinkBetween(child, router);
            AllowLinkBetween(child, leader);
            SuccessOrQuit(child.Get<Mle::Mle>().BecomeDetached());
            nexus.AdvanceTime(kAttachAsChildTime);
            VerifyOrQuit(child.Get<Mle::Mle>().IsChild());
            VerifyOrQuit(child.Get<Mle::Mle>().GetParent().GetRloc16() == leader.Get<Mle::Mle>().GetRloc16());

            afterParentChange = NodeCounterSnapshot::Capture(child);
            parentDelta       = NodeCounterDelta::Compute(beforeParentChange, afterParentChange);
            VerifyOrQuit(parentDelta.mMleCounters.mParentChanges >= 1);
            VerifyOrQuit(parentDelta.mMleCounters.mDetachedRole >= 1);
            VerifyOrQuit(parentDelta.mMleCounters.mChildRole >= 1);
            VerifyOrQuit(parentDelta.mMleRoleChanges >= 2);

            SuccessOrQuit(nexus.SetNodePowered(child.GetId(), false));
            beforeTxFail = NodeCounterSnapshot::Capture(leader);
            leader.SendEchoRequest(child.Get<Mle::Mle>().GetMeshLocalEid(), 0x1234, 16);
            nexus.AdvanceTime(5 * 1000);
            afterTxFail = NodeCounterSnapshot::Capture(leader);
            txFailDelta = NodeCounterDelta::Compute(beforeTxFail, afterTxFail);
            VerifyOrQuit(txFailDelta.mIpCounters.mTxFailure >= 1);
        }
#endif

        {
            NodeCounterSnapshot beforeReset = NodeCounterSnapshot::Capture(leader);
            NodeCounterSnapshot afterReset;
            NodeCounterDelta    resetDelta;

            VerifyOrQuit(beforeReset.mIpCounters.mTxSuccess > 0);
            VerifyOrQuit(beforeReset.mMleCounters.mLeaderRole > 0);

            leader.Get<MeshForwarder>().ResetCounters();
            leader.Get<Mle::Mle>().ResetCounters();

            afterReset = NodeCounterSnapshot::Capture(leader);
            resetDelta = NodeCounterDelta::Compute(beforeReset, afterReset);
            VerifyOrQuit(resetDelta.mIpCounters.mTxSuccess == 0);
            VerifyOrQuit(resetDelta.mIpCounters.mRxSuccess == 0);
            VerifyOrQuit(resetDelta.mIpCounters.mTxFailure == 0);
            VerifyOrQuit(resetDelta.mIpCounters.mRxFailure == 0);
            VerifyOrQuit(resetDelta.mMleRoleChanges == 0);
            VerifyOrQuit(resetDelta.mMleCounters.mLeaderRole == 0);
            VerifyOrQuit(resetDelta.mMleCounters.mTrackedTime == 0);
        }

        nexus.AdvanceTime(kCoapCacheExpireTime);
        VerifyOrQuit(NodeCounterSnapshot::HasDrainedBuffers(leader, false));
    }
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestKpiTrackerUnit();
    ot::Nexus::TestNodeCounterDeltaUnit();
    ot::Nexus::TestObserverLifecycleAndRoles();
    ot::Nexus::TestNodeCounterSnapshotLive();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    ot::Nexus::TestInstantModeKpiAndObserver();
    ot::Nexus::TestTimedModeAckAndObserver();
    ot::Nexus::TestTimedModeCcaAndNoAck();
    ot::Nexus::TestTimedModeCollisionsAndHalfDuplex();
#endif
    printf("All tests passed\n");
    return 0;
}
