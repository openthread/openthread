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

/**
 * @file
 *   This file includes definitions for the Nexus simulation KPI tracker.
 */

#ifndef OT_NEXUS_PLATFORM_NEXUS_KPI_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_KPI_HPP_

#include "openthread-core-config.h"

#include <map>

#include <stddef.h>
#include <stdint.h>

#include <openthread/thread.h>

namespace ot {
namespace Nexus {

/**
 * Represents the IEEE 802.15.4 MAC frame type extracted from the Frame Control Field (FCF).
 */
enum class MacFrameType : uint8_t
{
    kBeacon  = 0, ///< Beacon frame.
    kData    = 1, ///< Data frame.
    kAck     = 2, ///< Acknowledgment frame.
    kCommand = 3, ///< MAC Command frame.
    kUnknown = 7, ///< Unknown, reserved, or malformed frame type.
};

/**
 * Holds per-node (or aggregated total) radio, MAC, and network KPI counters.
 */
struct NodeKpi
{
    uint64_t mTxFrames        = 0; ///< Total transmitted radio frames (including ACKs).
    uint64_t mTxBytes         = 0; ///< Total transmitted PSDU bytes (including ACKs).
    uint64_t mTxAirtimeUs     = 0; ///< Total transmitted frame airtime in microseconds.
    uint64_t mTxAcked         = 0; ///< Number of ACK-requested transmissions that received an ACK.
    uint64_t mTxNoAck         = 0; ///< Number of ACK-requested transmissions that received no ACK.
    uint64_t mTxCcaFail       = 0; ///< Number of transmissions aborted due to CCA busy failure.
    uint64_t mRxOk            = 0; ///< Number of frames received cleanly (including ACKs).
    uint64_t mRxFcsErr        = 0; ///< Number of frames lost to BER/SIR noise or interference corruption.
    uint64_t mRxBytes         = 0; ///< Total PSDU bytes received cleanly.
    uint64_t mMacDataFrames   = 0; ///< Number of transmitted IEEE 802.15.4 Data frames.
    uint64_t mMacAckFrames    = 0; ///< Number of transmitted IEEE 802.15.4 ACK frames.
    uint64_t mMacCmdFrames    = 0; ///< Number of transmitted IEEE 802.15.4 MAC Command frames.
    uint64_t mMacBeaconFrames = 0; ///< Number of transmitted IEEE 802.15.4 Beacon frames.
    uint64_t mRoleChanges     = 0; ///< Number of observed Thread device role transitions.
};

/**
 * Holds a snapshot of global and per-node simulation KPIs.
 */
struct KpiSummary
{
    uint64_t                    mSimDurationUs           = 0;   ///< Simulation elapsed duration in microseconds.
    double                      mChannelUtilizationRatio = 0.0; ///< Ratio of total TX airtime to simulation duration.
    NodeKpi                     mTotal;                         ///< Aggregated KPI counters across all nodes.
    std::map<uint32_t, NodeKpi> mNodes;                         ///< Per-node KPI counters keyed by node ID.
};

/**
 * Tracks per-node and aggregate radio, MAC, and network KPIs across a Nexus simulation run.
 */
class KpiTracker
{
public:
    /**
     * Classifies the IEEE 802.15.4 MAC frame type from raw PSDU bytes.
     *
     * @param[in] aPsdu    A pointer to the PSDU buffer.
     * @param[in] aLength  The length of the PSDU buffer in bytes.
     *
     * @returns The classified `MacFrameType`, or `MacFrameType::kUnknown` if @p aPsdu is null, too short, too long,
     *          or carries an unrecognized frame type.
     */
    static MacFrameType ClassifyMacFrameType(const uint8_t *aPsdu, uint16_t aLength);

    /**
     * Resets all tracked per-node KPI counters and role-tracking state.
     */
    void Reset(void);

    /**
     * Records the start of an on-air radio frame transmission.
     *
     * @param[in] aNodeId     The transmitting node ID.
     * @param[in] aPsduBytes  The transmitted PSDU length in bytes.
     * @param[in] aDurationUs The frame air-time duration in microseconds.
     * @param[in] aFrameType  The classified IEEE 802.15.4 MAC frame type.
     */
    void RecordTxStart(uint32_t aNodeId, size_t aPsduBytes, uint64_t aDurationUs, MacFrameType aFrameType);

    /**
     * Records the completion outcome of a radio transmission attempt.
     *
     * @param[in] aNodeId        The transmitting node ID.
     * @param[in] aAckRequested  `true` if the frame requested an acknowledgment.
     * @param[in] aAcked         `true` if an acknowledgment was received cleanly.
     * @param[in] aCcaFail       `true` if transmission failed CCA before going on-air.
     */
    void RecordTxOutcome(uint32_t aNodeId, bool aAckRequested, bool aAcked, bool aCcaFail);

    /**
     * Records a frame reception outcome at a listening node.
     *
     * @param[in] aNodeId     The receiving node ID.
     * @param[in] aPsduBytes  The PSDU length in bytes.
     * @param[in] aOk         `true` if received cleanly, `false` if corrupted by BER/SIR interference.
     */
    void RecordRxOutcome(uint32_t aNodeId, size_t aPsduBytes, bool aOk);

    /**
     * Records an observed Thread device role for @p aNodeId, counting transitions relative to the prior role.
     *
     * The first observation for a node establishes its initial baseline role without incrementing `mRoleChanges`.
     *
     * @param[in] aNodeId  The node ID.
     * @param[in] aRole    The observed Thread device role.
     */
    void RecordRoleObservation(uint32_t aNodeId, otDeviceRole aRole);

    /**
     * Builds an aggregate and per-node KPI summary snapshot at simulation time @p aNowUs.
     *
     * @param[in] aNowUs  The current simulation elapsed time in microseconds.
     *
     * @returns The populated `KpiSummary` structure.
     */
    KpiSummary GetSummary(uint64_t aNowUs) const;

    /**
     * Looks up the tracked KPI counters for a specific node.
     *
     * @param[in] aNodeId  The node ID to look up.
     *
     * @returns A pointer to the node's `NodeKpi` counters, or `nullptr` if no counters exist for @p aNodeId.
     */
    const NodeKpi *GetNodeKpi(uint32_t aNodeId) const;

private:
    static void AccumulateKpi(NodeKpi &aDst, const NodeKpi &aSrc);

    std::map<uint32_t, NodeKpi>      mNodes;
    std::map<uint32_t, otDeviceRole> mLastRole;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_KPI_HPP_
