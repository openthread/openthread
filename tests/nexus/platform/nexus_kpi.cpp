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

#include "common/code_utils.hpp"

namespace ot {
namespace Nexus {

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

} // namespace Nexus
} // namespace ot
