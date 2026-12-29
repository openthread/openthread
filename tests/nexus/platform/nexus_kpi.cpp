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

#include "nexus_kpi.hpp"

#include <stdio.h>
#include <string.h>

#include "nexus_node.hpp"
#include "common/code_utils.hpp"
#include "common/num_utils.hpp"
#include "common/type_traits.hpp"

namespace ot {
namespace Nexus {

namespace {

template <typename UintType> UintType SubSaturated(UintType aAfter, UintType aBefore)
{
    static_assert(TypeTraits::IsUint<UintType>::kValue, "UintType must be an unsigned int (8, 16, 32, or 64 bit len)");

    return (aAfter >= aBefore) ? static_cast<UintType>(aAfter - aBefore) : 0;
}

} // namespace

void KpiTracker::AccumulateKpi(NodeKpi &aDst, const NodeKpi &aSrc)
{
    aDst.mTxFrames += aSrc.mTxFrames;
    aDst.mTxBytes += aSrc.mTxBytes;
    aDst.mTxAirtimeUs += aSrc.mTxAirtimeUs;
    aDst.mTxAcked += aSrc.mTxAcked;
    aDst.mTxNoAck += aSrc.mTxNoAck;
    aDst.mTxCcaFail += aSrc.mTxCcaFail;
    aDst.mRxOk += aSrc.mRxOk;
    aDst.mRxFcsErr += aSrc.mRxFcsErr;
    aDst.mRxBytes += aSrc.mRxBytes;
    aDst.mMacDataFrames += aSrc.mMacDataFrames;
    aDst.mMacAckFrames += aSrc.mMacAckFrames;
    aDst.mMacCmdFrames += aSrc.mMacCmdFrames;
    aDst.mMacBeaconFrames += aSrc.mMacBeaconFrames;
    aDst.mRoleChanges += aSrc.mRoleChanges;
}

MacFrameType KpiTracker::ClassifyMacFrameType(const uint8_t *aPsdu, uint16_t aLength)
{
    static constexpr uint16_t kMinPsduLength = 4;
    static constexpr uint16_t kMaxPsduLength = 127;
    static constexpr uint8_t  kFrameTypeMask = 0x07;
    static constexpr uint8_t  kMaxKnownType  = static_cast<uint8_t>(MacFrameType::kCommand);

    MacFrameType frameType = MacFrameType::kUnknown;

    VerifyOrExit((aPsdu != nullptr) && (aLength >= kMinPsduLength) && (aLength <= kMaxPsduLength));

    {
        uint8_t rawType = aPsdu[0] & kFrameTypeMask;

        if (rawType <= kMaxKnownType)
        {
            frameType = static_cast<MacFrameType>(rawType);
        }
    }

exit:
    return frameType;
}

void KpiTracker::Reset(void)
{
    mNodes.clear();
    mLastRole.clear();
}

void KpiTracker::RecordTxStart(uint32_t aNodeId, size_t aPsduBytes, uint64_t aDurationUs, MacFrameType aFrameType)
{
    NodeKpi &kpi = mNodes[aNodeId];

    kpi.mTxFrames++;
    kpi.mTxBytes += aPsduBytes;
    kpi.mTxAirtimeUs += aDurationUs;

    switch (aFrameType)
    {
    case MacFrameType::kBeacon:
        kpi.mMacBeaconFrames++;
        break;
    case MacFrameType::kData:
        kpi.mMacDataFrames++;
        break;
    case MacFrameType::kAck:
        kpi.mMacAckFrames++;
        break;
    case MacFrameType::kCommand:
        kpi.mMacCmdFrames++;
        break;
    case MacFrameType::kUnknown:
        break;
    }
}

void KpiTracker::RecordTxOutcome(uint32_t aNodeId, bool aAckRequested, bool aAcked, bool aCcaFail)
{
    VerifyOrExit(aCcaFail || aAckRequested);

    {
        NodeKpi &kpi = mNodes[aNodeId];

        if (aCcaFail)
        {
            kpi.mTxCcaFail++;
        }
        else if (aAcked)
        {
            kpi.mTxAcked++;
        }
        else
        {
            kpi.mTxNoAck++;
        }
    }

exit:
    return;
}

void KpiTracker::RecordRxOutcome(uint32_t aNodeId, size_t aPsduBytes, bool aOk)
{
    NodeKpi &kpi = mNodes[aNodeId];

    if (aOk)
    {
        kpi.mRxOk++;
        kpi.mRxBytes += aPsduBytes;
    }
    else
    {
        kpi.mRxFcsErr++;
    }
}

void KpiTracker::RecordRoleObservation(uint32_t aNodeId, otDeviceRole aRole)
{
    auto it = mLastRole.find(aNodeId);

    if (it == mLastRole.end())
    {
        mLastRole[aNodeId] = aRole;
    }
    else if (it->second != aRole)
    {
        it->second = aRole;
        mNodes[aNodeId].mRoleChanges++;
    }
}

KpiSummary KpiTracker::GetSummary(uint64_t aNowUs) const
{
    KpiSummary summary;

    summary.mSimDurationUs = aNowUs;
    summary.mNodes         = mNodes;

    for (const auto &entry : mNodes)
    {
        AccumulateKpi(summary.mTotal, entry.second);
    }

    if (summary.mSimDurationUs > 0)
    {
        summary.mChannelUtilizationRatio =
            static_cast<double>(summary.mTotal.mTxAirtimeUs) / static_cast<double>(summary.mSimDurationUs);
    }

    return summary;
}

const NodeKpi *KpiTracker::GetNodeKpi(uint32_t aNodeId) const
{
    auto it = mNodes.find(aNodeId);

    return (it != mNodes.end()) ? &it->second : nullptr;
}

NodeCounterSnapshot NodeCounterSnapshot::Capture(Node &aNode)
{
    NodeCounterSnapshot  snapshot;
    Instance::BufferInfo bufferInfo;

    snapshot.mNodeId = aNode.GetId();

    aNode.GetBufferInfo(bufferInfo);
    snapshot.mBufferInfo  = bufferInfo;
    snapshot.mIpCounters  = aNode.Get<MeshForwarder>().GetCounters();
    snapshot.mMleCounters = aNode.Get<Mle::Mle>().GetCounters();

    return snapshot;
}

std::map<uint32_t, NodeCounterSnapshot> NodeCounterSnapshot::Capture(const std::vector<Node *> &aNodes)
{
    std::map<uint32_t, NodeCounterSnapshot> snapshots;

    for (Node *node : aNodes)
    {
        if (node != nullptr)
        {
            snapshots.emplace(node->GetId(), Capture(*node));
        }
    }

    return snapshots;
}

void NodeCounterSnapshot::ResetPeakBuffers(Node &aNode) { aNode.ResetBufferInfo(); }

void NodeCounterSnapshot::ResetPeakBuffers(const std::vector<Node *> &aNodes)
{
    for (Node *node : aNodes)
    {
        if (node != nullptr)
        {
            ResetPeakBuffers(*node);
        }
    }
}

uint16_t NodeCounterSnapshot::GetCurrentUsedBuffers(Node &aNode)
{
    Instance::BufferInfo bufferInfo;
    uint16_t             used;

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    aNode.GetBufferInfo(bufferInfo);
    used = (bufferInfo.mFreeBuffers <= bufferInfo.mTotalBuffers)
               ? static_cast<uint16_t>(bufferInfo.mTotalBuffers - bufferInfo.mFreeBuffers)
               : 0;
#else
    aNode.ResetBufferInfo();
    aNode.GetBufferInfo(bufferInfo);
    used = bufferInfo.mMaxUsedBuffers;
#endif

    return used;
}

bool NodeCounterSnapshot::HasDrainedBuffers(Node &aNode, bool aAllowCoapCache)
{
    Instance::BufferInfo info;
    uint16_t             used;
    uint16_t             expectedCoap;
    bool                 drained = false;

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    aNode.GetBufferInfo(info);
    VerifyOrExit(info.mFreeBuffers <= info.mTotalBuffers);
    used = static_cast<uint16_t>(info.mTotalBuffers - info.mFreeBuffers);
#else
    aNode.ResetBufferInfo();
    aNode.GetBufferInfo(info);
    used = info.mMaxUsedBuffers;
#endif

    expectedCoap = aAllowCoapCache ? info.mCoapQueue.mNumBuffers : 0;
    VerifyOrExit(used == expectedCoap);

    drained = (info.m6loSendQueue.mNumBuffers == 0) && (info.m6loReassemblyQueue.mNumBuffers == 0) &&
              (info.mIp6Queue.mNumBuffers == 0) && (info.mMplQueue.mNumBuffers == 0) &&
              (info.mMleQueue.mNumBuffers == 0) && (info.mCoapSecureQueue.mNumBuffers == 0) &&
              (info.mApplicationCoapQueue.mNumBuffers == 0);

exit:
    return drained;
}

NodeCounterDelta NodeCounterDelta::Compute(const NodeCounterSnapshot &aBefore, const NodeCounterSnapshot &aAfter)
{
    NodeCounterDelta delta;

    delta.mNodeId          = (aBefore.mNodeId == aAfter.mNodeId) ? aAfter.mNodeId : kInvalidNodeId;
    delta.mTotalBuffers    = aAfter.mBufferInfo.mTotalBuffers;
    delta.mFreeBuffers     = aAfter.mBufferInfo.mFreeBuffers;
    delta.mPeakUsedBuffers = aAfter.mBufferInfo.mMaxUsedBuffers;

    delta.mIpCounters.mTxSuccess = SubSaturated(aAfter.mIpCounters.mTxSuccess, aBefore.mIpCounters.mTxSuccess);
    delta.mIpCounters.mRxSuccess = SubSaturated(aAfter.mIpCounters.mRxSuccess, aBefore.mIpCounters.mRxSuccess);
    delta.mIpCounters.mTxFailure = SubSaturated(aAfter.mIpCounters.mTxFailure, aBefore.mIpCounters.mTxFailure);
    delta.mIpCounters.mRxFailure = SubSaturated(aAfter.mIpCounters.mRxFailure, aBefore.mIpCounters.mRxFailure);

    delta.mMleCounters.mDisabledRole =
        SubSaturated(aAfter.mMleCounters.mDisabledRole, aBefore.mMleCounters.mDisabledRole);
    delta.mMleCounters.mDetachedRole =
        SubSaturated(aAfter.mMleCounters.mDetachedRole, aBefore.mMleCounters.mDetachedRole);
    delta.mMleCounters.mChildRole  = SubSaturated(aAfter.mMleCounters.mChildRole, aBefore.mMleCounters.mChildRole);
    delta.mMleCounters.mRouterRole = SubSaturated(aAfter.mMleCounters.mRouterRole, aBefore.mMleCounters.mRouterRole);
    delta.mMleCounters.mLeaderRole = SubSaturated(aAfter.mMleCounters.mLeaderRole, aBefore.mMleCounters.mLeaderRole);
    delta.mMleCounters.mAttachAttempts =
        SubSaturated(aAfter.mMleCounters.mAttachAttempts, aBefore.mMleCounters.mAttachAttempts);
    delta.mMleCounters.mPartitionIdChanges =
        SubSaturated(aAfter.mMleCounters.mPartitionIdChanges, aBefore.mMleCounters.mPartitionIdChanges);
    delta.mMleCounters.mBetterPartitionAttachAttempts = SubSaturated(
        aAfter.mMleCounters.mBetterPartitionAttachAttempts, aBefore.mMleCounters.mBetterPartitionAttachAttempts);
    delta.mMleCounters.mBetterParentAttachAttempts =
        SubSaturated(aAfter.mMleCounters.mBetterParentAttachAttempts, aBefore.mMleCounters.mBetterParentAttachAttempts);

    delta.mMleCounters.mDisabledTime =
        SubSaturated(aAfter.mMleCounters.mDisabledTime, aBefore.mMleCounters.mDisabledTime);
    delta.mMleCounters.mDetachedTime =
        SubSaturated(aAfter.mMleCounters.mDetachedTime, aBefore.mMleCounters.mDetachedTime);
    delta.mMleCounters.mChildTime   = SubSaturated(aAfter.mMleCounters.mChildTime, aBefore.mMleCounters.mChildTime);
    delta.mMleCounters.mRouterTime  = SubSaturated(aAfter.mMleCounters.mRouterTime, aBefore.mMleCounters.mRouterTime);
    delta.mMleCounters.mLeaderTime  = SubSaturated(aAfter.mMleCounters.mLeaderTime, aBefore.mMleCounters.mLeaderTime);
    delta.mMleCounters.mTrackedTime = SubSaturated(aAfter.mMleCounters.mTrackedTime, aBefore.mMleCounters.mTrackedTime);

    delta.mMleCounters.mParentChanges =
        SubSaturated(aAfter.mMleCounters.mParentChanges, aBefore.mMleCounters.mParentChanges);

    delta.mMleRoleChanges = static_cast<uint64_t>(delta.mMleCounters.mDisabledRole) + delta.mMleCounters.mDetachedRole +
                            delta.mMleCounters.mChildRole + delta.mMleCounters.mRouterRole +
                            delta.mMleCounters.mLeaderRole;

    return delta;
}

void NodeCounterDelta::Accumulate(const NodeCounterDelta &aOther)
{
    if ((mNodeId != kInvalidNodeId) && (mNodeId == aOther.mNodeId))
    {
        mTotalBuffers = aOther.mTotalBuffers;
        mFreeBuffers  = aOther.mFreeBuffers;
    }
    else
    {
        mNodeId       = kInvalidNodeId;
        mTotalBuffers = NodeCounterSnapshot::kUnknownBufferCount;
        mFreeBuffers  = NodeCounterSnapshot::kUnknownBufferCount;
    }

    mPeakUsedBuffers = Max(mPeakUsedBuffers, aOther.mPeakUsedBuffers);

    mIpCounters.mTxSuccess = AddSafely(mIpCounters.mTxSuccess, aOther.mIpCounters.mTxSuccess);
    mIpCounters.mRxSuccess = AddSafely(mIpCounters.mRxSuccess, aOther.mIpCounters.mRxSuccess);
    mIpCounters.mTxFailure = AddSafely(mIpCounters.mTxFailure, aOther.mIpCounters.mTxFailure);
    mIpCounters.mRxFailure = AddSafely(mIpCounters.mRxFailure, aOther.mIpCounters.mRxFailure);

    mMleCounters.mDisabledRole   = AddSafely(mMleCounters.mDisabledRole, aOther.mMleCounters.mDisabledRole);
    mMleCounters.mDetachedRole   = AddSafely(mMleCounters.mDetachedRole, aOther.mMleCounters.mDetachedRole);
    mMleCounters.mChildRole      = AddSafely(mMleCounters.mChildRole, aOther.mMleCounters.mChildRole);
    mMleCounters.mRouterRole     = AddSafely(mMleCounters.mRouterRole, aOther.mMleCounters.mRouterRole);
    mMleCounters.mLeaderRole     = AddSafely(mMleCounters.mLeaderRole, aOther.mMleCounters.mLeaderRole);
    mMleCounters.mAttachAttempts = AddSafely(mMleCounters.mAttachAttempts, aOther.mMleCounters.mAttachAttempts);
    mMleCounters.mPartitionIdChanges =
        AddSafely(mMleCounters.mPartitionIdChanges, aOther.mMleCounters.mPartitionIdChanges);
    mMleCounters.mBetterPartitionAttachAttempts =
        AddSafely(mMleCounters.mBetterPartitionAttachAttempts, aOther.mMleCounters.mBetterPartitionAttachAttempts);
    mMleCounters.mBetterParentAttachAttempts =
        AddSafely(mMleCounters.mBetterParentAttachAttempts, aOther.mMleCounters.mBetterParentAttachAttempts);

    mMleCounters.mDisabledTime = AddSafely(mMleCounters.mDisabledTime, aOther.mMleCounters.mDisabledTime);
    mMleCounters.mDetachedTime = AddSafely(mMleCounters.mDetachedTime, aOther.mMleCounters.mDetachedTime);
    mMleCounters.mChildTime    = AddSafely(mMleCounters.mChildTime, aOther.mMleCounters.mChildTime);
    mMleCounters.mRouterTime   = AddSafely(mMleCounters.mRouterTime, aOther.mMleCounters.mRouterTime);
    mMleCounters.mLeaderTime   = AddSafely(mMleCounters.mLeaderTime, aOther.mMleCounters.mLeaderTime);
    mMleCounters.mTrackedTime  = AddSafely(mMleCounters.mTrackedTime, aOther.mMleCounters.mTrackedTime);

    mMleCounters.mParentChanges = AddSafely(mMleCounters.mParentChanges, aOther.mMleCounters.mParentChanges);

    mMleRoleChanges = AddSafely(mMleRoleChanges, aOther.mMleRoleChanges);
}

std::string NodeCounterDelta::FormatSummary(const char *aLabel) const
{
    char        bufSection[64];
    char        countersSection[256];
    std::string label;
    std::string out;
    size_t      bufLen;
    size_t      countersLen;

    if ((aLabel != nullptr) && (aLabel[0] != '\0'))
    {
        label = aLabel;
    }
    else if (mNodeId != kInvalidNodeId)
    {
        char nodeLabel[32];

        snprintf(nodeLabel, sizeof(nodeLabel), "node=%lu", static_cast<unsigned long>(mNodeId));
        label = nodeLabel;
    }
    else
    {
        label = "total";
    }

    if ((mTotalBuffers != NodeCounterSnapshot::kUnknownBufferCount) &&
        (mFreeBuffers != NodeCounterSnapshot::kUnknownBufferCount))
    {
        snprintf(bufSection, sizeof(bufSection), "buf(peak=%u free=%u/%u)", mPeakUsedBuffers, mFreeBuffers,
                 mTotalBuffers);
    }
    else
    {
        snprintf(bufSection, sizeof(bufSection), "buf(peak=%u)", mPeakUsedBuffers);
    }

    snprintf(countersSection, sizeof(countersSection),
             "ip6(tx=%lu rx=%lu tx_fail=%lu rx_fail=%lu) "
             "mle(role_chg=%llu dis=%u det=%u child=%u rtr=%u ldr=%u parent_chg=%u)",
             static_cast<unsigned long>(mIpCounters.mTxSuccess), static_cast<unsigned long>(mIpCounters.mRxSuccess),
             static_cast<unsigned long>(mIpCounters.mTxFailure), static_cast<unsigned long>(mIpCounters.mRxFailure),
             static_cast<unsigned long long>(mMleRoleChanges), mMleCounters.mDisabledRole, mMleCounters.mDetachedRole,
             mMleCounters.mChildRole, mMleCounters.mRouterRole, mMleCounters.mLeaderRole, mMleCounters.mParentChanges);

    bufLen      = strlen(bufSection);
    countersLen = strlen(countersSection);

    out.reserve(label.size() + 2 + bufLen + 1 + countersLen);
    out.append(label);
    out.append(": ");
    out.append(bufSection, bufLen);
    out.push_back(' ');
    out.append(countersSection, countersLen);

    return out;
}

NodeCounterSummary NodeCounterSummary::Compute(const std::map<uint32_t, NodeCounterSnapshot> &aBefore,
                                               const std::map<uint32_t, NodeCounterSnapshot> &aAfter)
{
    NodeCounterSummary summary;

    for (const auto &entry : aAfter)
    {
        auto             it = aBefore.find(entry.first);
        NodeCounterDelta delta;

        if (it != aBefore.end())
        {
            delta = NodeCounterDelta::Compute(it->second, entry.second);
        }
        else
        {
            NodeCounterSnapshot baseline;

            baseline.mNodeId = entry.first;
            delta            = NodeCounterDelta::Compute(baseline, entry.second);
        }

        summary.mTotal.Accumulate(delta);
        summary.mNodes.emplace(entry.first, delta);
    }

    return summary;
}

void NodeCounterSummary::Accumulate(const NodeCounterSummary &aOther)
{
    for (const auto &entry : aOther.mNodes)
    {
        auto result = mNodes.insert(entry);

        if (!result.second)
        {
            result.first->second.Accumulate(entry.second);
        }
    }

    mTotal.Accumulate(aOther.mTotal);
}

const NodeCounterDelta *NodeCounterSummary::GetNodeDelta(uint32_t aNodeId) const
{
    auto it = mNodes.find(aNodeId);

    return (it != mNodes.end()) ? &it->second : nullptr;
}

} // namespace Nexus
} // namespace ot
