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
#include <stddef.h>
#include <stdint.h>

#include "nexus_prng.hpp"

namespace ot {
namespace Nexus {

/**
 * Holds configurable parameters for the opt-in infrastructure interface WAN link model.
 *
 * When `mEnabled` is `false` (default) and no per-node override enables modeling for a sender, `Core::ProcessInfraIf()`
 * delivers packets synchronously with zero delay. When enabled globally or via a per-node override, each sender has an
 * independent full-duplex egress bottleneck queue that serializes packets at `mBitrateBps` (when non-zero), applies
 * tail-drop queue limits on packets currently queued for serialization (`enqueueTimeUs` until `txEndUs`), evaluates
 * opt-in ECN CE marking thresholds against the sender's egress queue state, and schedules delivery after `mLatencyUs`
 * plus symmetric deterministic jitter in `[-mJitterUs, +mJitterUs]` (clamped to `>= 0`).
 */
struct InfraIfLinkParams
{
    bool     mEnabled      = false; ///< Enable opt-in asynchronous WAN delay, bandwidth, queue, and loss modeling.
    uint64_t mLatencyUs    = 0;     ///< Base one-way propagation delay in microseconds.
    uint64_t mJitterUs     = 0;     ///< Symmetric deterministic jitter half-range `[-mJitterUs, +mJitterUs]` in us.
    bool     mAllowReorder = false; ///< Allow jitter to reorder packets from the same sender (`false` enforces FIFO).
    uint64_t mBitrateBps   = 0;     ///< Bottleneck egress bitrate in bits per second (`0` = unlimited).
    uint32_t mMaxQueuePackets     = 0; ///< Per-sender egress serialization queue packet limit (`0` = unlimited).
    uint32_t mMaxQueueBytes       = 0; ///< Per-sender egress serialization queue byte limit (`0` = unlimited).
    uint32_t mEcnThresholdPackets = 0; ///< Mark ECN CE when per-sender queued packets reach this (`0` = disabled).
    uint32_t mEcnThresholdBytes   = 0; ///< Mark ECN CE when per-sender queued bytes reach this (`0` = disabled).
    uint64_t mEcnThresholdDelayUs =
        0;                           ///< Mark ECN CE when per-packet queuing delay reaches this in us (`0` = disabled).
    double mLossRate        = 0.0;   ///< Independent deterministic packet loss probability in `[0.0, 1.0]`.
    bool   mBypassLinkLocal = false; ///< Bypass link model for link-local IPv6 traffic (e.g., ND, RA, mDNS, TREL).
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
    uint64_t mEcnMarkedPackets    = 0; ///< Modeled ECT(0)/ECT(1) IPv6 packets marked ECN CE (`0b11`).
    uint32_t mCurrentQueuePackets = 0; ///< Aggregate packets currently queued for serialization across all senders.
    uint32_t mCurrentQueueBytes   = 0; ///< Aggregate bytes currently queued for serialization across all senders.
    uint32_t mPeakQueuePackets    = 0; ///< Peak aggregate queued packet count observed.
    uint32_t mPeakQueueBytes      = 0; ///< Peak aggregate queued byte count observed.
};

/**
 * Models opt-in WAN propagation delay, jitter, reordering, bottleneck serialization, finite egress queues, ECN CE
 * marking, per-sender asymmetric link overrides, and deterministic packet loss for Nexus `InfraIf` traffic.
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
        bool       mMarkEcnCe   = false;     ///< `true` if an ECN threshold triggered CE marking for this packet.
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
     * Updates the global default link model parameters.
     *
     * Non-finite or negative `mLossRate` values are clamped to `0.0`, and values above `1.0` are clamped to `1.0`.
     *
     * @param[in] aParams  The new parameter set.
     */
    void SetParams(const InfraIfLinkParams &aParams);

    /**
     * Returns the currently configured global default link model parameters.
     *
     * @returns A const reference to the active global `InfraIfLinkParams`.
     */
    const InfraIfLinkParams &GetParams(void) const { return mParams; }

    /**
     * Sets or replaces per-sender link model parameters for @p aNodeId.
     *
     * Non-finite or negative `mLossRate` values are clamped to `0.0`, and values above `1.0` are clamped to `1.0`.
     *
     * @param[in] aNodeId  The source node ID.
     * @param[in] aParams  The per-node parameter set overriding the global defaults for @p aNodeId.
     */
    void SetNodeParams(uint32_t aNodeId, const InfraIfLinkParams &aParams);

    /**
     * Clears any per-sender parameter override for @p aNodeId so it falls back to the global parameters.
     *
     * @param[in] aNodeId  The source node ID.
     */
    void ClearNodeParams(uint32_t aNodeId);

    /**
     * Clears all per-sender parameter overrides so all nodes fall back to the global parameters.
     */
    void ClearAllNodeParams(void);

    /**
     * Indicates whether a per-sender parameter override is configured for @p aNodeId.
     *
     * @param[in] aNodeId  The source node ID.
     *
     * @retval true   A per-node override exists for @p aNodeId.
     * @retval false  No per-node override exists for @p aNodeId.
     */
    bool HasNodeParams(uint32_t aNodeId) const { return mNodeParams.find(aNodeId) != mNodeParams.end(); }

    /**
     * Returns the effective link model parameters for @p aNodeId.
     *
     * Returns the per-node override if one is configured for @p aNodeId, otherwise falls back to the global
     * `InfraIfLinkParams`.
     *
     * @param[in] aNodeId  The source node ID.
     *
     * @returns A const reference to the effective `InfraIfLinkParams` for @p aNodeId.
     */
    const InfraIfLinkParams &GetEffectiveParams(uint32_t aNodeId) const;

    /**
     * Indicates whether the WAN link model is enabled globally or for at least one per-node override.
     *
     * @retval true   The WAN link model is enabled globally or for at least one node.
     * @retval false  Neither global parameters nor any per-node override enables the WAN link model.
     */
    bool IsEnabled(void) const { return mParams.mEnabled || (mEnabledNodeOverrideCount > 0); }

    /**
     * Indicates whether the WAN link model is enabled for egress traffic from @p aNodeId.
     *
     * @param[in] aNodeId  The source node ID.
     *
     * @retval true   The WAN link model is enabled for @p aNodeId.
     * @retval false  The WAN link model is disabled for @p aNodeId (synchronous zero-delay delivery).
     */
    bool IsEnabledFor(uint32_t aNodeId) const { return GetEffectiveParams(aNodeId).mEnabled; }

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
     * Clears all per-sender queue state, per-node parameter overrides, and statistics and reseeds the PRNG while
     * preserving global parameters.
     */
    void Reset(void);

    /**
     * Advances the link model clock and drains any packets whose serialization completed at or before @p aNowUs.
     *
     * @param[in] aNowUs  The current simulation time in microseconds.
     */
    void AdvanceTime(uint64_t aNowUs);

    /**
     * Removes per-sender egress queue state for @p aNodeId and updates aggregate queue gauges while preserving any
     * per-node parameter override.
     *
     * @param[in] aNodeId  The ID of the node whose egress queue should be cleared.
     */
    void ClearNodeQueue(uint32_t aNodeId);

    /**
     * Removes per-sender egress queue state and any per-node parameter override for a removed node and updates
     * aggregate queue gauges.
     *
     * @param[in] aNodeId  The ID of the removed node.
     */
    void RemoveNode(uint32_t aNodeId);

    /**
     * Submits an outgoing `InfraIf` packet to the link model for queue admission, deterministic loss, serialization,
     * ECN CE threshold evaluation, and delay computation using the effective parameters for @p aSrcNodeId.
     *
     * @param[in] aSrcNodeId    The source node ID (identifies the independent full-duplex egress queue).
     * @param[in] aPacketBytes  The IPv6 packet size in bytes.
     * @param[in] aNowUs        The submission timestamp in microseconds.
     *
     * @returns The `SubmitResult` describing whether the packet was accepted, whether ECN CE marking was triggered,
     *          and its scheduled delivery timestamp.
     */
    SubmitResult Submit(uint32_t aSrcNodeId, uint32_t aPacketBytes, uint64_t aNowUs);

    /**
     * Records that a previously accepted packet was delivered to at least one powered destination node.
     */
    void RecordDelivered(void) { mStats.mDeliveredPackets++; }

    /**
     * Records that an ECN-capable (`ECT(0)` or `ECT(1)`) IPv6 packet was marked Congestion Experienced (`CE`).
     */
    void RecordEcnMarked(void) { mStats.mEcnMarkedPackets++; }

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

    static InfraIfLinkParams SanitizeParams(const InfraIfLinkParams &aParams);

    uint64_t SampleUniformInclusive(uint64_t aMaxInclusive);
    uint64_t SamplePropagationDelayUs(const InfraIfLinkParams &aParams);
    void     DrainQueues(uint64_t aNowUs);
    void     ResetIdleDeliveryState(uint32_t aNodeId);
    void     UpdateQueueStats(void);

    InfraIfLinkParams                     mParams;
    std::map<uint32_t, InfraIfLinkParams> mNodeParams;
    size_t                                mEnabledNodeOverrideCount;
    InfraIfLinkStats                      mStats;
    Prng                                  mRng;
    uint64_t                              mSeed;
    uint64_t                              mTotalQueuedPackets;
    uint64_t                              mTotalQueuedBytes;
    std::map<uint32_t, SenderQueueState>  mSenderQueues;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_INFRA_IF_LINK_HPP_
