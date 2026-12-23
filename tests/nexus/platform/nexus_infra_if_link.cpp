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

#include "nexus_infra_if_link.hpp"

#include <cmath>

#include "common/code_utils.hpp"
#include "common/num_utils.hpp"
#include "common/numeric_limits.hpp"

namespace ot {
namespace Nexus {

InfraIfLinkModel::InfraIfLinkModel(uint64_t aSeed)
    : mEnabledNodeOverrideCount(0)
    , mRng(aSeed)
    , mSeed(aSeed)
    , mTotalQueuedPackets(0)
    , mTotalQueuedBytes(0)
{
}

InfraIfLinkParams InfraIfLinkModel::SanitizeParams(const InfraIfLinkParams &aParams)
{
    InfraIfLinkParams params = aParams;

    if (!std::isfinite(params.mLossRate) || (params.mLossRate <= 0.0))
    {
        params.mLossRate = 0.0;
    }
    else if (params.mLossRate >= 1.0)
    {
        params.mLossRate = 1.0;
    }

    return params;
}

void InfraIfLinkModel::ResetIdleDeliveryState(uint32_t aNodeId)
{
    auto it = mSenderQueues.find(aNodeId);

    VerifyOrExit(it != mSenderQueues.end());

    if (it->second.mQueue.empty())
    {
        it->second.mHasDelivered    = false;
        it->second.mLastDeliverAtUs = 0;
    }

exit:
    return;
}

void InfraIfLinkModel::SetParams(const InfraIfLinkParams &aParams)
{
    bool wasEnabled = mParams.mEnabled;

    mParams = SanitizeParams(aParams);

    if (!wasEnabled && mParams.mEnabled)
    {
        for (auto &entry : mSenderQueues)
        {
            if (!HasNodeParams(entry.first) && entry.second.mQueue.empty())
            {
                entry.second.mHasDelivered    = false;
                entry.second.mLastDeliverAtUs = 0;
            }
        }
    }
}

void InfraIfLinkModel::SetNodeParams(uint32_t aNodeId, const InfraIfLinkParams &aParams)
{
    bool              wasEnabled = IsEnabledFor(aNodeId);
    InfraIfLinkParams sanitized  = SanitizeParams(aParams);
    auto              it         = mNodeParams.find(aNodeId);

    if (it != mNodeParams.end())
    {
        if (it->second.mEnabled)
        {
            mEnabledNodeOverrideCount--;
        }

        it->second = sanitized;
    }
    else
    {
        mNodeParams.emplace(aNodeId, sanitized);
    }

    if (sanitized.mEnabled)
    {
        mEnabledNodeOverrideCount++;
    }

    if (!wasEnabled && sanitized.mEnabled)
    {
        ResetIdleDeliveryState(aNodeId);
    }
}

void InfraIfLinkModel::ClearNodeParams(uint32_t aNodeId)
{
    auto it = mNodeParams.find(aNodeId);
    bool wasEnabled;

    VerifyOrExit(it != mNodeParams.end());

    wasEnabled = it->second.mEnabled;

    if (wasEnabled)
    {
        mEnabledNodeOverrideCount--;
    }

    mNodeParams.erase(it);

    if (!wasEnabled && mParams.mEnabled)
    {
        ResetIdleDeliveryState(aNodeId);
    }

exit:
    return;
}

void InfraIfLinkModel::ClearAllNodeParams(void)
{
    if (mParams.mEnabled)
    {
        for (const auto &entry : mNodeParams)
        {
            if (!entry.second.mEnabled)
            {
                ResetIdleDeliveryState(entry.first);
            }
        }
    }

    mNodeParams.clear();
    mEnabledNodeOverrideCount = 0;
}

const InfraIfLinkParams &InfraIfLinkModel::GetEffectiveParams(uint32_t aNodeId) const
{
    auto it = mNodeParams.find(aNodeId);

    return (it != mNodeParams.end()) ? it->second : mParams;
}

void InfraIfLinkModel::ResetStats(void)
{
    mStats = InfraIfLinkStats{};
    UpdateQueueStats();
}

void InfraIfLinkModel::Seed(uint64_t aSeed)
{
    mSeed = aSeed;
    mRng.Seed(aSeed);
}

void InfraIfLinkModel::Reset(void)
{
    mSenderQueues.clear();
    mNodeParams.clear();
    mEnabledNodeOverrideCount = 0;
    mTotalQueuedPackets       = 0;
    mTotalQueuedBytes         = 0;
    mStats                    = InfraIfLinkStats{};
    mRng.Seed(mSeed);
}

void InfraIfLinkModel::AdvanceTime(uint64_t aNowUs)
{
    VerifyOrExit(!mSenderQueues.empty());
    DrainQueues(aNowUs);

exit:
    return;
}

void InfraIfLinkModel::ClearNodeQueue(uint32_t aNodeId)
{
    auto queueIt = mSenderQueues.find(aNodeId);

    VerifyOrExit(queueIt != mSenderQueues.end());

    mTotalQueuedPackets -= queueIt->second.mQueuedPackets;
    mTotalQueuedBytes -= queueIt->second.mQueuedBytes;
    mSenderQueues.erase(queueIt);
    UpdateQueueStats();

exit:
    return;
}

void InfraIfLinkModel::RemoveNode(uint32_t aNodeId)
{
    ClearNodeQueue(aNodeId);
    ClearNodeParams(aNodeId);
}

uint64_t InfraIfLinkModel::CalcTxDurationUs(uint32_t aPacketBytes, uint64_t aBitrateBps)
{
    uint64_t durationUs = 0;
    uint64_t bitsMicro;
    uint64_t quotient;
    uint64_t remainder;

    VerifyOrExit((aPacketBytes > 0) && (aBitrateBps > 0));

    // `aPacketBytes` is 32-bit, so `aPacketBytes * 8 * 1000000 <= 3.44e16 < UINT64_MAX`.
    bitsMicro  = static_cast<uint64_t>(aPacketBytes) * kBitsPerByte * kUsPerSec;
    quotient   = bitsMicro / aBitrateBps;
    remainder  = bitsMicro % aBitrateBps;
    durationUs = quotient + ((remainder != 0) ? 1ULL : 0ULL);

exit:
    return durationUs;
}

uint64_t InfraIfLinkModel::SampleUniformInclusive(uint64_t aMaxInclusive)
{
    uint64_t result = 0;

    VerifyOrExit(aMaxInclusive > 0);

    if (aMaxInclusive == NumericLimits<uint64_t>::kMax)
    {
        result = mRng.NextU64();
        ExitNow();
    }

    {
        uint64_t range     = aMaxInclusive + 1;
        uint64_t threshold = (NumericLimits<uint64_t>::kMax - aMaxInclusive) % range;
        uint64_t value;

        do
        {
            value = mRng.NextU64();
        } while (value < threshold);

        result = value % range;
    }

exit:
    return result;
}

uint64_t InfraIfLinkModel::SamplePropagationDelayUs(const InfraIfLinkParams &aParams)
{
    uint64_t delayUs = aParams.mLatencyUs;
    uint64_t jitter;
    uint64_t sample;

    VerifyOrExit(aParams.mJitterUs > 0);

    jitter = Min(aParams.mJitterUs, NumericLimits<uint64_t>::kMax / 2);
    sample = SampleUniformInclusive(jitter * 2);

    if (sample >= jitter)
    {
        delayUs = AddSafely(aParams.mLatencyUs, sample - jitter);
    }
    else
    {
        uint64_t negOffset = jitter - sample;

        delayUs = (aParams.mLatencyUs > negOffset) ? (aParams.mLatencyUs - negOffset) : 0;
    }

exit:
    return delayUs;
}

void InfraIfLinkModel::DrainQueues(uint64_t aNowUs)
{
    for (auto it = mSenderQueues.begin(); it != mSenderQueues.end();)
    {
        SenderQueueState &queue = it->second;

        while (!queue.mQueue.empty() && (queue.mQueue.front().mTxEndUs <= aNowUs))
        {
            const QueuedPacket &pkt = queue.mQueue.front();

            queue.mQueuedPackets--;
            queue.mQueuedBytes -= pkt.mLengthBytes;
            mTotalQueuedPackets--;
            mTotalQueuedBytes -= pkt.mLengthBytes;
            queue.mQueue.pop_front();
        }

        if (queue.mQueue.empty() && (queue.mNextTxFreeUs <= aNowUs) &&
            (!queue.mHasDelivered || (queue.mLastDeliverAtUs <= aNowUs)))
        {
            it = mSenderQueues.erase(it);
        }
        else
        {
            ++it;
        }
    }

    UpdateQueueStats();
}

void InfraIfLinkModel::UpdateQueueStats(void)
{
    mStats.mCurrentQueuePackets = ClampToUint32(mTotalQueuedPackets);
    mStats.mCurrentQueueBytes   = ClampToUint32(mTotalQueuedBytes);
    mStats.mPeakQueuePackets    = Max(mStats.mPeakQueuePackets, mStats.mCurrentQueuePackets);
    mStats.mPeakQueueBytes      = Max(mStats.mPeakQueueBytes, mStats.mCurrentQueueBytes);
}

InfraIfLinkModel::SubmitResult InfraIfLinkModel::Submit(uint32_t aSrcNodeId, uint32_t aPacketBytes, uint64_t aNowUs)
{
    SubmitResult             result;
    const InfraIfLinkParams &params = GetEffectiveParams(aSrcNodeId);

    if (!params.mEnabled)
    {
        result.mAccepted    = true;
        result.mDropReason  = kDropNone;
        result.mMarkEcnCe   = false;
        result.mTxEndUs     = aNowUs;
        result.mDeliverAtUs = aNowUs;
        ExitNow();
    }

    if (!mSenderQueues.empty())
    {
        DrainQueues(aNowUs);
    }

    mStats.mSubmittedPackets++;

    {
        auto     it            = mSenderQueues.find(aSrcNodeId);
        uint64_t queuedPackets = (it != mSenderQueues.end()) ? it->second.mQueuedPackets : 0;
        uint64_t queuedBytes   = (it != mSenderQueues.end()) ? it->second.mQueuedBytes : 0;

        if (((params.mMaxQueuePackets > 0) && (queuedPackets >= params.mMaxQueuePackets)) ||
            ((params.mMaxQueueBytes > 0) &&
             ((queuedBytes > params.mMaxQueueBytes) || (aPacketBytes > (params.mMaxQueueBytes - queuedBytes)))))
        {
            mStats.mDroppedQueueFull++;
            result.mDropReason = kDropQueueFull;
            ExitNow();
        }

        if ((params.mLossRate >= 1.0) || ((params.mLossRate > 0.0) && (mRng.NextUnitDouble() < params.mLossRate)))
        {
            mStats.mDroppedLoss++;
            result.mDropReason = kDropLoss;
            ExitNow();
        }

        {
            SenderQueueState &queue          = (it != mSenderQueues.end()) ? it->second : mSenderQueues[aSrcNodeId];
            uint64_t          txStartUs      = Max(aNowUs, queue.mNextTxFreeUs);
            uint64_t          txDurUs        = CalcTxDurationUs(aPacketBytes, params.mBitrateBps);
            uint64_t          txEndUs        = AddSafely(txStartUs, txDurUs);
            uint64_t          queuingDelayUs = txStartUs - aNowUs;
            uint64_t          propDelayUs    = SamplePropagationDelayUs(params);
            uint64_t          deliverAtUs    = AddSafely(txEndUs, propDelayUs);
            bool              markEcnCe      = false;

            queue.mNextTxFreeUs = txEndUs;

            if (txDurUs > 0)
            {
                queue.mQueue.push_back(QueuedPacket{txEndUs, aPacketBytes});
                queue.mQueuedPackets++;
                queue.mQueuedBytes += aPacketBytes;
                mTotalQueuedPackets++;
                mTotalQueuedBytes += aPacketBytes;
                UpdateQueueStats();
            }

            if (((params.mEcnThresholdPackets > 0) && (queue.mQueuedPackets >= params.mEcnThresholdPackets)) ||
                ((params.mEcnThresholdBytes > 0) && (queue.mQueuedBytes >= params.mEcnThresholdBytes)) ||
                ((params.mEcnThresholdDelayUs > 0) && (queuingDelayUs >= params.mEcnThresholdDelayUs)))
            {
                markEcnCe = true;
            }

            if (queue.mHasDelivered)
            {
                if (deliverAtUs < queue.mLastDeliverAtUs)
                {
                    if (!params.mAllowReorder)
                    {
                        deliverAtUs = queue.mLastDeliverAtUs;
                    }
                    else
                    {
                        mStats.mReorderedPackets++;
                    }
                }

                queue.mLastDeliverAtUs = Max(queue.mLastDeliverAtUs, deliverAtUs);
            }
            else
            {
                queue.mHasDelivered    = true;
                queue.mLastDeliverAtUs = deliverAtUs;
            }

            result.mAccepted    = true;
            result.mDropReason  = kDropNone;
            result.mMarkEcnCe   = markEcnCe;
            result.mTxEndUs     = txEndUs;
            result.mDeliverAtUs = deliverAtUs;
        }
    }

exit:
    return result;
}

} // namespace Nexus
} // namespace ot
