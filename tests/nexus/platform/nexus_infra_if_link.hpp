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

#ifndef OT_NEXUS_PLATFORM_NEXUS_INFRA_IF_LINK_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_INFRA_IF_LINK_HPP_

#include "openthread-core-config.h"

#include <deque>
#include <map>
#include <stdint.h>

#include "nexus_prng.hpp"

namespace ot {
namespace Nexus {

/**
 * Holds configurable parameters for the opt-in infrastructure interface WAN link model.
 *
 * When `mEnabled` is `false` (default), `Core::ProcessInfraIf()` delivers packets synchronously with zero delay.
 * When `mEnabled` is `true`, each sender has an independent full-duplex egress bottleneck queue that serializes
 * packets at `mBitrateBps` (when non-zero), applies tail-drop queue limits on packets currently queued for
 * serialization (`enqueueTimeUs` until `txEndUs`), and schedules delivery after `mLatencyUs` plus symmetric
 * deterministic jitter in `[-mJitterUs, +mJitterUs]` (clamped to `>= 0`).
 */
struct InfraIfLinkParams
{
    bool     mEnabled      = false;  ///< Enable opt-in asynchronous WAN delay, bandwidth, queue, and loss modeling.
    uint64_t mLatencyUs    = 0;      ///< Base one-way propagation delay in microseconds.
    uint64_t mJitterUs     = 0;      ///< Symmetric deterministic jitter half-range `[-mJitterUs, +mJitterUs]` in us.
    bool     mAllowReorder = false;  ///< Allow jitter to reorder packets from the same sender (`false` enforces FIFO).
    uint64_t mBitrateBps   = 0;      ///< Bottleneck egress bitrate in bits per second (`0` = unlimited).
    uint32_t mMaxQueuePackets = 0;   ///< Per-sender egress serialization queue packet limit (`0` = unlimited).
    uint32_t mMaxQueueBytes   = 0;   ///< Per-sender egress serialization queue byte limit (`0` = unlimited).
    double   mLossRate        = 0.0; ///< Independent deterministic packet loss probability in `[0.0, 1.0]`.
    bool     mBypassLinkLocal = false; ///< Bypass link model for link-local IPv6 traffic (e.g., ND, RA, mDNS, TREL).
};

/**
 * Tracks aggregate statistics for the infrastructure interface WAN link model.
 */
struct InfraIfLinkStats
{
    uint64_t mSubmittedPackets    = 0; ///< Total modeled packets submitted to the link model.
    uint64_t mDeliveredPackets    = 0; ///< Total modeled packets delivered to at least one powered node.
    uint64_t mDroppedQueueFull    = 0; ///< Packets tail-dropped due to egress queue packet or byte caps.
    uint64_t mDroppedLoss         = 0; ///< Packets dropped due to deterministic `mLossRate`.
    uint64_t mReorderedPackets    = 0; ///< Packets scheduled earlier than a prior packet from the same sender.
    uint32_t mCurrentQueuePackets = 0; ///< Aggregate packets currently queued for serialization across all senders.
    uint32_t mCurrentQueueBytes   = 0; ///< Aggregate bytes currently queued for serialization across all senders.
    uint32_t mPeakQueuePackets    = 0; ///< Peak aggregate queued packet count observed.
    uint32_t mPeakQueueBytes      = 0; ///< Peak aggregate queued byte count observed.
};

/**
 * Models opt-in WAN propagation delay, jitter, reordering, bottleneck serialization, finite egress queues, and
 * deterministic packet loss for Nexus `InfraIf` traffic.
 */
class InfraIfLinkModel
{
public:
    /**
     * Defines reasons why a submitted packet may be dropped by the link model.
     */
    enum DropReason : uint8_t
    {
        kDropNone,      ///< Packet was accepted for scheduled delivery.
        kDropLoss,      ///< Packet was dropped by `mLossRate`.
        kDropQueueFull, ///< Packet was tail-dropped due to `mMaxQueuePackets` or `mMaxQueueBytes`.
    };

    /**
     * Describes the disposition and scheduled timings of a submitted packet.
     */
    struct SubmitResult
    {
        bool       mAccepted    = false;     ///< `true` if packet should be scheduled for delivery.
        DropReason mDropReason  = kDropNone; ///< Drop reason when `mAccepted` is `false`.
        uint64_t   mTxEndUs     = 0;         ///< Serialization completion timestamp in microseconds.
        uint64_t   mDeliverAtUs = 0;         ///< Scheduled arrival timestamp in microseconds.
    };

    /**
     * Initializes the link model with default disabled parameters and a deterministic PRNG seed.
     *
     * @param[in] aSeed  The initial 64-bit PRNG seed.
     */
    explicit InfraIfLinkModel(uint64_t aSeed = Prng::kDefaultSeed);

    /**
     * Updates the link model parameters.
     *
     * Non-finite or negative `mLossRate` values are clamped to `0.0`, and values above `1.0` are clamped to `1.0`.
     *
     * @param[in] aParams  The new parameter set.
     */
    void SetParams(const InfraIfLinkParams &aParams);

    /**
     * Returns the currently configured link model parameters.
     *
     * @returns A const reference to the active `InfraIfLinkParams`.
     */
    const InfraIfLinkParams &GetParams(void) const { return mParams; }

    /**
     * Indicates whether the WAN link model is currently enabled.
     *
     * @retval true   The WAN link model is enabled.
     * @retval false  The WAN link model is disabled (synchronous zero-delay delivery).
     */
    bool IsEnabled(void) const { return mParams.mEnabled; }

    /**
     * Returns the current link model statistics.
     *
     * @returns A const reference to the `InfraIfLinkStats`.
     */
    const InfraIfLinkStats &GetStats(void) const { return mStats; }

    /**
     * Resets cumulative packet counters and peak queue watermarks while preserving live queue occupancy.
     */
    void ResetStats(void);

    /**
     * Reseeds the deterministic PRNG used for jitter and packet loss sampling.
     *
     * @param[in] aSeed  The 64-bit PRNG seed.
     */
    void Seed(uint64_t aSeed);

    /**
     * Clears all per-sender queue state and statistics and reseeds the PRNG while preserving configured parameters.
     */
    void Reset(void);

    /**
     * Advances the link model clock and drains any packets whose serialization completed at or before @p aNowUs.
     *
     * @param[in] aNowUs  The current simulation time in microseconds.
     */
    void AdvanceTime(uint64_t aNowUs);

    /**
     * Removes per-sender egress queue state for a removed node and updates aggregate queue gauges.
     *
     * @param[in] aNodeId  The ID of the removed node.
     */
    void RemoveNode(uint32_t aNodeId);

    /**
     * Submits an outgoing `InfraIf` packet to the link model for queue admission, deterministic loss, serialization,
     * and delay computation.
     *
     * @param[in] aSrcNodeId    The source node ID (identifies the independent full-duplex egress queue).
     * @param[in] aPacketBytes  The IPv6 packet size in bytes.
     * @param[in] aNowUs        The submission timestamp in microseconds.
     *
     * @returns The `SubmitResult` describing whether the packet was accepted and its scheduled delivery timestamp.
     */
    SubmitResult Submit(uint32_t aSrcNodeId, uint32_t aPacketBytes, uint64_t aNowUs);

    /**
     * Records that a previously accepted packet was delivered to at least one powered destination node.
     */
    void RecordDelivered(void) { mStats.mDeliveredPackets++; }

    /**
     * Computes the overflow-safe serialization duration `ceil(aPacketBytes * 8 * 1000000 / aBitrateBps)` in
     * microseconds.
     *
     * @param[in] aPacketBytes  The packet size in bytes.
     * @param[in] aBitrateBps   The bottleneck link bitrate in bits per second (`0` = unlimited).
     *
     * @returns The serialization duration in microseconds (`0` if @p aPacketBytes or @p aBitrateBps is `0`).
     */
    static uint64_t CalcTxDurationUs(uint32_t aPacketBytes, uint64_t aBitrateBps);

private:
    static constexpr uint64_t kBitsPerByte = 8;
    static constexpr uint64_t kUsPerSec    = 1000000;

    struct QueuedPacket
    {
        uint64_t mTxEndUs;
        uint32_t mLengthBytes;
    };

    struct SenderQueueState
    {
        std::deque<QueuedPacket> mQueue;
        uint64_t                 mNextTxFreeUs    = 0;
        uint64_t                 mLastDeliverAtUs = 0;
        uint64_t                 mQueuedPackets   = 0;
        uint64_t                 mQueuedBytes     = 0;
        bool                     mHasDelivered    = false;
    };

    uint64_t SampleUniformInclusive(uint64_t aMaxInclusive);
    uint64_t SamplePropagationDelayUs(void);
    void     DrainQueues(uint64_t aNowUs);
    void     UpdateQueueStats(void);

    InfraIfLinkParams                    mParams;
    InfraIfLinkStats                     mStats;
    Prng                                 mRng;
    uint64_t                             mSeed;
    uint64_t                             mTotalQueuedPackets;
    uint64_t                             mTotalQueuedBytes;
    std::map<uint32_t, SenderQueueState> mSenderQueues;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_INFRA_IF_LINK_HPP_
