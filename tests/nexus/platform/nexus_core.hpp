/*
 *  Copyright (c) 2024, The OpenThread Authors.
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

#ifndef OT_NEXUS_PLATFORM_NEXUS_CORE_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_CORE_HPP_

#include "openthread-core-config.h"

#include <deque>
#include <map>
#include <memory>
#include <stdio.h>
#include <unordered_map>
#include <vector>

#include "nexus_alarm.hpp"
#include "nexus_external_node.hpp"
#include "nexus_impairment.hpp"
#include "nexus_infra_if_link.hpp"
#include "nexus_kpi.hpp"
#include "nexus_observer.hpp"
#include "nexus_pcap.hpp"
#include "nexus_prng.hpp"
#include "nexus_radio.hpp"
#include "nexus_radio_model.hpp"
#include "nexus_replay.hpp"
#include "nexus_scheduler.hpp"
#include "nexus_spatial_index.hpp"
#include "nexus_utils.hpp"
#include "common/array.hpp"
#include "common/owning_list.hpp"
#include "instance/instance.hpp"
#include "net/ip6_address.hpp"
#include "thread/key_manager.hpp"

namespace ot {
namespace Nexus {

class Node;

class Core
{
    friend class PacketImpairment;

public:
    static constexpr uint64_t kDefaultRandomSeed = Prng::kDefaultSeed;

    Core(void);
    ~Core(void);

    static Core &Get(void) { return *sCore; }

    /**
     * Returns a pointer to the active `Core` instance, or `nullptr` if none is active.
     *
     * @returns A pointer to the active `Core` instance, or `nullptr`.
     */
    static Core *GetActive(void) { return sCore; }

    void AddObserver(Observer &aObserver) { mObservers.Push(aObserver); }
    void RemoveObserver(Observer &aObserver);
    void NotifyHeartbeat(void);
    void NotifyDumpState(void);

    /**
     * Creates a new simulated node with the next available auto-assigned node ID.
     *
     * Auto-assigned IDs start at `0`, advance from the current auto-allocation cursor (wrapping to `0` after
     * `kInvalidNodeId - 1`), and skip reserved sentinel IDs (`kBroadcastNodeId`, `kInvalidNodeId`) as well as any IDs
     * already in use.
     *
     * @returns A reference to the newly created `Node`.
     */
    Node &CreateNode(void);

    /**
     * Creates a new simulated node with a caller-specified node ID.
     *
     * If @p aNodeId is greater than or equal to the current auto-allocation cursor, the cursor advances to the next
     * valid ID after @p aNodeId (wrapping to `0` after `kInvalidNodeId - 1`) so subsequent `CreateNode()` calls do not
     * collide.
     *
     * @param[in]  aNodeId   The explicit node ID to assign. Must not be `kBroadcastNodeId` or `kInvalidNodeId`.
     * @param[out] aOutNode  A reference to a pointer that receives the newly created `Node`, or `nullptr` on error.
     *
     * @retval kErrorNone         Successfully created the node.
     * @retval kErrorInvalidArgs  @p aNodeId is a reserved ID (`kBroadcastNodeId` or `kInvalidNodeId`).
     * @retval kErrorAlready      A node with @p aNodeId already exists.
     */
    Error CreateNodeWithId(uint32_t aNodeId, Node *&aOutNode);

    /**
     * Removes and destroys a simulated node by its ID.
     *
     * Cancels any pending alarms, scheduled transmissions, energy scans, and queued actions for the node, removes it
     * from all lookup and spatial indices, frees the node instance, and notifies attached observers via
     * `Observer::OnNodeRemoved()`. Historical `KpiTracker` counters for @p aNodeId remain preserved until
     * `Core::Reset()`.
     *
     * @note Must not be called reentrantly from simulation or observer callbacks during `AdvanceTime()` or
     *       `AdvanceTimeUs()`.
     *
     * @param[in] aNodeId  The ID of the node to remove.
     *
     * @retval kErrorNone      Successfully removed the node.
     * @retval kErrorNotFound  No node with @p aNodeId exists.
     */
    Error RemoveNode(uint32_t aNodeId);

    Node *FindNodeById(uint32_t aNodeId);

    /**
     * Finds the RF endpoint snapshot for a node by its ID.
     *
     * @param[in]  aNodeId       The node ID to look up.
     * @param[out] aOutEndpoint  A reference to populate with the endpoint snapshot if found.
     *
     * @retval TRUE   An endpoint with @p aNodeId was found and written to @p aOutEndpoint.
     * @retval FALSE  No node with @p aNodeId exists.
     */
    bool FindRadioEndpoint(uint32_t aNodeId, RadioEndpoint &aOutEndpoint) const;

    Node *FindNodeByExtAddress(const Mac::ExtAddress &aExtAddress);

    LinkedList<Node> &GetNodes(void) { return mNodes; }

    TimeMilli GetNow(void) { return TimeMilli(static_cast<uint32_t>(mNow / 1000u)); }
    TimeMicro GetNowMicro(void) { return TimeMicro(static_cast<uint32_t>(mNow)); }
    uint64_t  GetNowMicro64(void) const { return mNow; }

    /**
     * Sets the initial simulation clock in microseconds.
     *
     * Must be called while no in-process or external nodes exist and no scheduler events are pending (e.g., on a fresh
     * `Core` or immediately after `Reset()`). Resets the radio model state, synchronizes its clock to @p aStartTimeUs,
     * and notifies attached observers via `Observer::OnClearEvents()`.
     *
     * @param[in] aStartTimeUs  The starting simulation time in microseconds.
     *
     * @retval kErrorNone          Successfully updated the simulation start time.
     * @retval kErrorInvalidState  Nodes already exist or scheduler events are pending.
     */
    Error SetStartTimeUs(uint64_t aStartTimeUs);

    /**
     * Advances simulation virtual time by @p aDuration milliseconds.
     *
     * Equivalent to calling `AdvanceTimeUs(static_cast<uint64_t>(aDuration) * 1000u)`.
     *
     * @param[in] aDuration  The duration to advance in milliseconds.
     *
     * @sa AdvanceTimeUs
     */
    void AdvanceTime(uint32_t aDuration);

    /**
     * Advances simulation virtual time by @p aDurationUs microseconds.
     *
     * Dispatches all scheduled events with timestamps less than or equal to the target time, updates the radio and
     * infrastructure link model clocks, and drains pending node actions (tasklets, radio transmissions, and
     * infrastructure interface packets). Calling with `0` drains pending actions and dispatches any events already due
     * at the current timestamp without advancing the simulation clock. If adding @p aDurationUs to the current time
     * would overflow `uint64_t`, the target timestamp saturates at `NumericLimits<uint64_t>::kMax`.
     *
     * @param[in] aDurationUs  The duration to advance in microseconds.
     *
     * @sa AdvanceTime
     */
    void AdvanceTimeUs(uint64_t aDurationUs);

    bool IsUiConnected(void) const;

    void Reset(void);
    void SetNodeEnabled(uint32_t aNodeId, bool aEnabled);

    /**
     * Sets the power state of a simulated node by its ID.
     *
     * Powering off abruptly halts the node without graceful Thread detach. Powering back on performs a cold boot
     * via `Node::Reset()`, preserving persisted `Settings` and node properties.
     *
     * @param[in] aNodeId   The ID of the node.
     * @param[in] aPowered  `true` to power on the node, `false` to abruptly power it off.
     *
     * @retval kErrorNone      Successfully updated the node's power state.
     * @retval kErrorNotFound  No node with @p aNodeId exists.
     */
    Error SetNodePowered(uint32_t aNodeId, bool aPowered);

    /**
     * Sets the simulation random seed and immediately reseeds the PRNG.
     *
     * @param[in] aSeed  The 64-bit random seed.
     */
    void SetRandomSeed(uint64_t aSeed);

    /**
     * Returns the current simulation random seed.
     *
     * @returns The 64-bit random seed.
     */
    uint64_t GetRandomSeed(void) const { return mRandomSeed; }

    /**
     * Returns the deterministic PRNG owned by the simulation core.
     *
     * @returns A reference to the `Prng` instance.
     */
    Prng &GetPrng(void) { return mPrng; }

    /**
     * Starts capturing radio frames and infrastructure packets to a PCAPNG file.
     *
     * If @p aFilename is non-null and non-empty, any previously open PCAPNG file is closed first and the captured
     * frame counter is reset to zero.
     *
     * @param[in] aFilename  The PCAPNG file path to open for writing.
     *
     * @retval kErrorNone            Successfully opened the file and wrote the header blocks.
     * @retval kErrorInvalidArgs     @p aFilename is `nullptr` or empty.
     * @retval kErrorFailed          Failed to open the file or write the header blocks.
     * @retval kErrorNotImplemented  PCAPNG capture is not supported on this platform.
     */
    Error StartPcap(const char *aFilename) { return mPcap.Open(aFilename); }

    /**
     * Stops PCAPNG capture and closes the current capture file, if open.
     *
     * The captured frame counter is preserved after closing.
     */
    void StopPcap(void) { mPcap.Close(); }

    /**
     * Indicates whether PCAPNG capture is currently active.
     *
     * @retval TRUE   A PCAPNG capture file is open.
     * @retval FALSE  No PCAPNG capture file is open.
     */
    bool IsPcapOpen(void) const { return mPcap.IsOpen(); }

    /**
     * Returns the number of frames and packets written to the current or most recent PCAPNG capture.
     *
     * @returns The captured frame count.
     */
    uint64_t GetPcapFrameCount(void) const { return mPcap.GetFrameCount(); }

    /**
     * Starts recording simulation events to a `viz_rpc_v1` JSONL replay file.
     *
     * If @p aFilename is non-null and non-empty, any previously open replay file is closed first, the recorded event
     * counter is reset to zero, and an initial `event.snapshot` of the current simulation state is written.
     *
     * @param[in] aFilename  The JSONL replay file path to open for writing.
     *
     * @retval kErrorNone            Successfully opened the file and wrote the initial snapshot.
     * @retval kErrorInvalidArgs     @p aFilename is `nullptr` or empty.
     * @retval kErrorFailed          Failed to open the file or write the initial snapshot.
     * @retval kErrorNotImplemented  Replay recording is not supported on this platform.
     */
    Error StartReplay(const char *aFilename);

    /**
     * Stops JSONL replay recording and closes the current replay file, if open.
     *
     * The recorded event counter is preserved after closing.
     */
    void StopReplay(void);

    /**
     * Indicates whether JSONL replay recording is currently active.
     *
     * @retval TRUE   A JSONL replay file is open.
     * @retval FALSE  No JSONL replay file is open.
     */
    bool IsReplayOpen(void) const { return mReplay.IsOpen(); }

    /**
     * Returns the number of JSONL events written to the current or most recent replay recording.
     *
     * @returns The recorded event count.
     */
    uint64_t GetReplayEventCount(void) const { return mReplay.GetEventCount(); }

    /**
     * Enables or disables writing OpenThread node logs (`otPlatLogOutput()`) and Nexus platform logs (`Nexus::Log()`)
     * to `stdout`.
     *
     * Enabled (`true`) by default. Disabling `stdout` output does not affect saving node logs to file
     * (`OT_NEXUS_SAVE_LOGS`) or notifying attached observers via `Observer::OnLogOutput()`. This host configuration
     * setting is preserved across `Reset()`.
     *
     * @param[in] aEnable  `true` to print logs to `stdout`, `false` to suppress `stdout` output.
     */
    void SetLogToStdout(bool aEnable) { mLogToStdout = aEnable; }

    /**
     * Indicates whether OpenThread node logs (`otPlatLogOutput()`) and Nexus platform logs (`Nexus::Log()`) are
     * written to `stdout`.
     *
     * @retval TRUE   Log output is printed to `stdout`.
     * @retval FALSE  Log output is suppressed from `stdout`.
     */
    bool IsLogToStdoutEnabled(void) const { return mLogToStdout; }

    /**
     * Returns the spatial index owned by the simulation core.
     *
     * @returns A const reference to the `SpatialIndex` instance.
     */
    const SpatialIndex &GetSpatialIndex(void) const { return mSpatialIndex; }

    /**
     * Returns the discrete-event scheduler owned by the simulation core.
     *
     * @returns A reference to the `Scheduler` instance.
     */
    Scheduler &GetScheduler(void) { return mScheduler; }

    /**
     * Returns the configurable RF radio model owned by the simulation core.
     *
     * @returns A reference to the `RadioModel` instance.
     */
    RadioModel &GetRadioModel(void) { return mRadioModel; }

    /**
     * Returns the configurable RF radio model owned by the simulation core.
     *
     * @returns A const reference to the `RadioModel` instance.
     */
    const RadioModel &GetRadioModel(void) const { return mRadioModel; }

    /**
     * Returns the KPI tracker owned by the simulation core.
     *
     * @returns A reference to the `KpiTracker` instance.
     */
    KpiTracker &GetKpiTracker(void) { return mKpiTracker; }

    /**
     * Returns the KPI tracker owned by the simulation core.
     *
     * @returns A const reference to the `KpiTracker` instance.
     */
    const KpiTracker &GetKpiTracker(void) const { return mKpiTracker; }

    /**
     * Returns a snapshot of global and per-node KPIs at the current simulation time.
     *
     * @returns The populated `KpiSummary` structure.
     */
    KpiSummary GetKpiSummary(void) const { return mKpiTracker.GetSummary(mNow); }

    /**
     * Sets or clears the opt-in infrastructure-interface packet impairment hook.
     *
     * The hook is cleared automatically on `Reset()`.
     *
     * @param[in] aHook     The impairment hook callback, or `nullptr` to disable.
     * @param[in] aContext  Opaque user context passed to @p aHook.
     */
    void SetInfraIfImpairmentHook(InfraIfImpairmentHook aHook, void *aContext = nullptr);

    /**
     * Sets or clears the opt-in IEEE 802.15.4 radio impairment hook.
     *
     * The hook is cleared automatically on `Reset()`.
     *
     * @param[in] aHook     The impairment hook callback, or `nullptr` to disable.
     * @param[in] aContext  Opaque user context passed to @p aHook.
     */
    void SetRadioImpairmentHook(RadioImpairmentHook aHook, void *aContext = nullptr);

    /**
     * Sets or clears the opt-in inbound Thread-netif IPv6 datagram impairment hook.
     *
     * The hook intercepts plaintext IPv6 datagrams arriving from the Thread mesh at `Ip6::Ip6::HandleDatagram()`,
     * after 6LoWPAN reassembly and before upper-layer (TCP/UDP/ICMPv6) processing or IPv6 forwarding. The hook is
     * cleared automatically on `Reset()`.
     *
     * @param[in] aHook     The impairment hook callback, or `nullptr` to disable.
     * @param[in] aContext  Opaque user context passed to @p aHook.
     */
    void SetThreadIp6ImpairmentHook(ThreadIp6ImpairmentHook aHook, void *aContext = nullptr);

    /**
     * Returns the configurable infrastructure interface WAN link model owned by the simulation core.
     *
     * @returns A reference to the `InfraIfLinkModel` instance.
     */
    InfraIfLinkModel &GetInfraIfLinkModel(void) { return mInfraIfLinkModel; }

    /**
     * Returns the configurable infrastructure interface WAN link model owned by the simulation core.
     *
     * @returns A const reference to the `InfraIfLinkModel` instance.
     */
    const InfraIfLinkModel &GetInfraIfLinkModel(void) const { return mInfraIfLinkModel; }

    /**
     * Updates the global default parameters for the infrastructure interface WAN link model.
     *
     * @param[in] aParams  The new link model parameter set.
     */
    void SetInfraIfLinkParams(const InfraIfLinkParams &aParams);

    /**
     * Sets or replaces per-sender WAN link model parameters for @p aNodeId.
     *
     * Overrides the global parameters set by `SetInfraIfLinkParams()` for egress packets sent by @p aNodeId.
     *
     * @param[in] aNodeId  The source node ID.
     * @param[in] aParams  The per-node link model parameter set.
     */
    void SetNodeInfraIfLinkParams(uint32_t aNodeId, const InfraIfLinkParams &aParams);

    /**
     * Clears any per-sender WAN link model parameter override for @p aNodeId so it falls back to global parameters.
     *
     * @param[in] aNodeId  The source node ID.
     */
    void ClearNodeInfraIfLinkParams(uint32_t aNodeId);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // External node bridge API

    /**
     * Registers an external node with the simulation core.
     *
     * Allocates a unique node ID from the shared `Core` ID sequence so it never collides with in-process `Node` IDs,
     * inserts the node into `SpatialIndex`, and attaches its callbacks to the shared IEEE 802.15.4 radio and
     * infrastructure-interface media.
     *
     * @param[in]  aConfig     Initial spatial, radio, power, and infrastructure-interface configuration.
     * @param[in]  aCallbacks  Callback hooks invoked for radio RX, TX completion, energy scan, and InfraIf RX.
     * @param[out] aOutNodeId  Receives the allocated unique node ID on success, or `kInvalidNodeId` on error.
     *
     * @retval kErrorNone         Successfully registered the external node.
     * @retval kErrorInvalidArgs  @p aConfig.mChannel is not a valid IEEE 802.15.4 channel.
     * @retval kErrorNoBufs       No unused valid node IDs remain.
     */
    Error RegisterExternalNode(const ExternalNodeConfig    &aConfig,
                               const ExternalNodeCallbacks &aCallbacks,
                               uint32_t                    &aOutNodeId);

    /**
     * Registers an external node with a caller-specified node ID.
     *
     * Inserts the node into `SpatialIndex` and attaches its callbacks to the shared IEEE 802.15.4 radio and
     * infrastructure-interface media. If @p aNodeId is greater than or equal to the current auto-allocation cursor,
     * the cursor advances to the next valid ID after @p aNodeId (wrapping to `0` after `kInvalidNodeId - 1`) so
     * subsequent auto-allocated `CreateNode()` and `RegisterExternalNode()` calls do not collide.
     *
     * @param[in] aNodeId     The explicit node ID to assign. Must not be `kBroadcastNodeId` or `kInvalidNodeId`.
     * @param[in] aConfig     Initial spatial, radio, power, and infrastructure-interface configuration.
     * @param[in] aCallbacks  Callback hooks invoked for radio RX, TX completion, energy scan, and InfraIf RX.
     *
     * @retval kErrorNone         Successfully registered the external node.
     * @retval kErrorInvalidArgs  @p aNodeId is a reserved ID (`kBroadcastNodeId` or `kInvalidNodeId`), or
     *                            @p aConfig.mChannel is not a valid IEEE 802.15.4 channel.
     * @retval kErrorAlready      An in-process or external node with @p aNodeId already exists.
     */
    Error RegisterExternalNodeWithId(uint32_t                     aNodeId,
                                     const ExternalNodeConfig    &aConfig,
                                     const ExternalNodeCallbacks &aCallbacks);

    /**
     * Unregisters and destroys an external node by its ID.
     *
     * Cancels all pending or active radio transmissions, pending or on-air ACKs, energy scans, queued
     * infrastructure-interface packets, scheduled infrastructure-interface link deliveries, and deferred impairment
     * deliveries for @p aNodeId, removes it from `SpatialIndex` and `InfraIfLinkModel`, and notifies attached observers
     * via `Observer::OnNodeRemoved()`.
     *
     * @param[in] aNodeId  The ID of the external node to unregister.
     *
     * @retval kErrorNone      Successfully unregistered the external node.
     * @retval kErrorNotFound  No external node with @p aNodeId exists.
     */
    Error UnregisterExternalNode(uint32_t aNodeId);

    /**
     * Indicates whether an external node with @p aNodeId is currently registered.
     *
     * @param[in] aNodeId  The node ID to query.
     *
     * @retval TRUE   An external node with @p aNodeId is registered.
     * @retval FALSE  No external node with @p aNodeId exists.
     */
    bool HasExternalNode(uint32_t aNodeId) const;

    /**
     * Updates the 3D position of an external node and refreshes its `SpatialIndex` entry.
     *
     * @param[in] aNodeId  The external node ID.
     * @param[in] aX       X coordinate.
     * @param[in] aY       Y coordinate.
     * @param[in] aZ       Z coordinate.
     *
     * @retval kErrorNone      Successfully updated position.
     * @retval kErrorNotFound  No external node with @p aNodeId exists.
     */
    Error SetExternalNodePosition(uint32_t aNodeId, float aX, float aY, float aZ = 0.0f);

    /**
     * Sets the hard radio range limit for transmissions from an external node.
     *
     * Non-positive or non-finite values disable the hard range cutoff (stored as `0.0f`).
     *
     * @param[in] aNodeId  The external node ID.
     * @param[in] aRange   Maximum transmission range, or `<= 0.0f` for unbounded range.
     *
     * @retval kErrorNone      Successfully updated radio range.
     * @retval kErrorNotFound  No external node with @p aNodeId exists.
     */
    Error SetExternalNodeRadioRange(uint32_t aNodeId, float aRange);

    /**
     * Sets the power state of an external node.
     *
     * Powering off cancels all pending or active radio transmissions, pending or on-air ACKs, energy scans, queued
     * infrastructure-interface packets, scheduled infrastructure-interface link deliveries, and deferred impairment
     * deliveries for @p aNodeId, and clears @p aNodeId's egress queue in `InfraIfLinkModel` while preserving any
     * per-node link parameter override.
     *
     * @param[in] aNodeId   The external node ID.
     * @param[in] aPowered  `true` to power on the external node, `false` to abruptly power it off.
     *
     * @retval kErrorNone      Successfully updated power state.
     * @retval kErrorNotFound  No external node with @p aNodeId exists.
     */
    Error SetExternalNodePowered(uint32_t aNodeId, bool aPowered);

    /**
     * Updates the radio channel, transmit power, and idle receive state of an external node.
     *
     * Changing the channel or disabling idle reception (@p aRxOn is `false`) aborts any pending or on-air ACKs from
     * the external node.
     *
     * @param[in] aNodeId   The external node ID.
     * @param[in] aChannel  IEEE 802.15.4 channel number.
     * @param[in] aTxPower  Transmit power in dBm.
     * @param[in] aRxOn     `true` to receive frames when idle, `false` to disable idle reception.
     *
     * @retval kErrorNone         Successfully updated radio state.
     * @retval kErrorNotFound     No external node with @p aNodeId exists.
     * @retval kErrorInvalidArgs  @p aChannel is not a valid IEEE 802.15.4 channel.
     */
    Error SetExternalNodeRadioState(uint32_t aNodeId, uint8_t aChannel, int8_t aTxPower, bool aRxOn);

    /**
     * Enables or disables infrastructure-interface participation for an external node.
     *
     * Disabling clears any queued outbound infrastructure-interface packets, cancels pending deferred
     * infrastructure-interface deliveries targeting @p aNodeId without affecting radio activity, and clears @p
     * aNodeId's egress queue in `InfraIfLinkModel` while preserving any per-node link parameter override.
     *
     * @param[in] aNodeId   The external node ID.
     * @param[in] aEnabled  `true` to enable InfraIf packet delivery and transmission, `false` to disable.
     *
     * @retval kErrorNone      Successfully updated InfraIf state.
     * @retval kErrorNotFound  No external node with @p aNodeId exists.
     */
    Error SetExternalNodeInfraIfEnabled(uint32_t aNodeId, bool aEnabled);

    /**
     * Submits an IEEE 802.15.4 radio frame transmission from an external node onto the shared medium.
     *
     * Completion is always delivered asynchronously via `ExternalNodeCallbacks::mOnRadioTxDone` during
     * `AdvanceTime()` / `AdvanceTimeUs()` (at `mNow` in instant radio model mode, or after optional CCA, frame
     * air-time, and optional ACK turnaround/air-time or timeout in timed radio model mode).
     *
     * In timed mode, when @p aRequest.mCsmaCaEnabled is `true`, CCA samples co-channel RSSI against
     * @p aRequest.mCcaThreshold after `Radio::kCcaDurationUs` and reports `kErrorChannelAccessFailure` if the channel
     * is busy. When @p aRequest.mAckRequested is `true`, completion delivers the received ACK with `kErrorNone`, or
     * `nullptr` with `kErrorNoAck` if no ACK arrives within `Radio::kAckWaitTimeoutUs` or an ACK is corrupted or
     * dropped.
     *
     * @param[in] aNodeId   The transmitting external node ID.
     * @param[in] aRequest  Transmission parameters and PSDU payload.
     *
     * @retval kErrorNone          Successfully accepted the transmission request.
     * @retval kErrorNotFound      No external node with @p aNodeId exists.
     * @retval kErrorInvalidState  The external node is powered off.
     * @retval kErrorInvalidArgs   @p aRequest.mPsdu is `nullptr`, @p aRequest.mLength is outside
     *                             `1..OT_RADIO_FRAME_MAX_SIZE`, or @p aRequest.mChannel is invalid.
     * @retval kErrorBusy          The external node already has a transmission, energy scan, or ACK in flight.
     */
    Error SubmitExternalRadioTx(uint32_t aNodeId, const ExternalRadioTxRequest &aRequest);

    /**
     * Samples the instantaneous co-channel RSSI at an external node's position.
     *
     * @param[in] aNodeId   The external node ID.
     * @param[in] aChannel  The IEEE 802.15.4 channel number to sample.
     *
     * @returns The sampled RSSI in dBm, `Radio::kRadioSensitivity` in instant mode, or `OT_RADIO_RSSI_INVALID` if
     *          @p aNodeId is unknown, powered off, or @p aChannel is invalid.
     */
    int8_t SampleExternalNodeRssi(uint32_t aNodeId, uint8_t aChannel);

    /**
     * Starts an energy scan for an external node over @p aDurationMs milliseconds.
     *
     * Peak channel energy is reported asynchronously via `ExternalNodeCallbacks::mOnEnergyScanDone` when the scan
     * duration elapses in `AdvanceTime()` / `AdvanceTimeUs()`.
     *
     * @param[in] aNodeId      The scanning external node ID.
     * @param[in] aChannel     The IEEE 802.15.4 channel number to scan.
     * @param[in] aDurationMs  Scan duration in milliseconds.
     *
     * @retval kErrorNone          Successfully started the energy scan.
     * @retval kErrorNotFound      No external node with @p aNodeId exists.
     * @retval kErrorInvalidState  The external node is powered off.
     * @retval kErrorInvalidArgs   @p aChannel is not a valid IEEE 802.15.4 channel.
     * @retval kErrorBusy          The external node is already scanning, transmitting, or sending an ACK.
     */
    Error StartExternalNodeEnergyScan(uint32_t aNodeId, uint8_t aChannel, uint16_t aDurationMs);

    /**
     * Submits a raw IPv6 packet from an external node onto the shared infrastructure interface.
     *
     * Delivery occurs during `AdvanceTime()` / `AdvanceTimeUs()` with Ethernet PCAP capture, optional
     * `InfraIfImpairmentHook` processing, and optional `InfraIfLinkModel` modeling.
     *
     * @param[in] aNodeId  The source external node ID.
     * @param[in] aBytes   Pointer to raw IPv6 packet bytes.
     * @param[in] aLength  Length of @p aBytes in bytes.
     *
     * @retval kErrorNone          Successfully enqueued the packet for delivery.
     * @retval kErrorNotFound      No external node with @p aNodeId exists.
     * @retval kErrorInvalidState  The external node is powered off or has InfraIf disabled.
     * @retval kErrorInvalidArgs   @p aBytes is `nullptr`, @p aLength is smaller than `sizeof(Ip6::Header)`, or the
     *                             IPv6 version field is not `6`.
     */
    Error SubmitExternalInfraIfPacket(uint32_t aNodeId, const uint8_t *aBytes, uint16_t aLength);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Test specific helper methods

    void SaveTestInfo(const char *aFilename, Node *aLeaderNode = nullptr);
    void AddNetworkKey(const NetworkKey &aKey);
    void AddTestVar(const char *aName, const char *aValue);
    void AddTestVar(const char *aName, uint32_t aValue);
    void AddOmrPrefixTestVar(const char *aName, Node &aNode);
    void SendAndVerifyEchoRequest(Node               &aSender,
                                  const Ip6::Address &aDestination,
                                  uint16_t            aPayloadSize     = 0,
                                  uint8_t             aHopLimit        = Ip6::kDefaultHopLimit,
                                  uint32_t            aResponseTimeout = 1000);

    void SendAndVerifyEchoRequest(Node               &aSender,
                                  const Ip6::Address &aExpectedSource,
                                  const Ip6::Address &aDestination,
                                  uint16_t            aPayloadSize     = 0,
                                  uint8_t             aHopLimit        = Ip6::kDefaultHopLimit,
                                  uint32_t            aResponseTimeout = 1000,
                                  bool                aForceSource     = true);

    void SendAndVerifyNoEchoResponse(Node               &aSender,
                                     const Ip6::Address &aDestination,
                                     uint16_t            aPayloadSize     = 0,
                                     uint8_t             aHopLimit        = Ip6::kDefaultHopLimit,
                                     uint32_t            aResponseTimeout = 1000);

    void SendAndVerifyNoEchoResponse(Node               &aSender,
                                     const Ip6::Address &aSrcAddress,
                                     const Ip6::Address &aDestination,
                                     uint16_t            aPayloadSize     = 0,
                                     uint8_t             aHopLimit        = Ip6::kDefaultHopLimit,
                                     uint32_t            aResponseTimeout = 1000);

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    // Used by platform implementation

    void ScheduleAlarmMilli(Node &aNode);
    void ScheduleAlarmMicro(Node &aNode);
    void ScheduleRadioTx(Node &aNode);
    void ScheduleEnergyScan(Node &aNode, uint16_t aScanDuration);
    void AbortPendingAcksFrom(uint32_t aAckNodeId, Radio &aAckRadio);
    void ReleaseAck(uint32_t aAckNodeId,
                    bool     aAckIsExternal,
                    bool     aOnAir,
                    uint64_t aExtInstanceToken,
                    uint64_t aExtPowerOffCount);
    void MarkPendingAction(Node &aNode);
    void ClearPendingAction(Node &aNode);
    void CancelImpairmentEventsForNode(uint32_t aNodeId);
    void SyncThreadIp6RxHook(Node &aNode);
    void NotifyNodeStateChanged(Node &aNode);
    void NotifyObserversNodeStateChanged(Node &aNode);
    void NotifyLogOutput(uint32_t aNodeId, otLogLevel aLogLevel, const char *aLogLine);

    /**
     * Updates the spatial index entry for a node.
     *
     * @param[in] aNode  The node whose position changed.
     */
    void UpdateNodePosition(const Node &aNode);
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    /**
     * Updates the extended address index entry for a node.
     *
     * @param[in] aNode        The node whose extended address changed.
     * @param[in] aExtAddress  The new extended address in big-endian byte order.
     */
    void UpdateNodeExtAddress(Node &aNode, const Mac::ExtAddress &aExtAddress);

    /**
     * Removes the extended address index entry for a node, if indexed.
     *
     * @param[in] aNode  The node to remove from the extended address index.
     */
    void RemoveNodeExtAddress(Node &aNode);
#endif

    Node *FindNodeByAddress(const Ip6::Address &aAddress);
    bool  IsThreadAddress(const Ip6::Address &aAddress);
    Node *FindNodeByThreadAddress(const Ip6::Address &aAddress);
    Node *FindNodeByInfraIfAddress(const Ip6::Address &aAddress);

    static void HandleNeighborTableChanged(otNeighborTableEvent aEvent, const otNeighborTableEntryInfo *aInfo);
    static void HandleStateChanged(otChangedFlags aFlags, void *aContext);

private:
    static constexpr uint8_t  kDefaultRxLqi        = 255;
    static constexpr uint64_t kInfraIfLinkSeedSalt = 0x517cc1b727220a95ULL;

    struct ScheduledInfraIfDelivery
    {
        uint64_t              mDeliveryId          = 0;
        Scheduler::EventId    mEventId             = Scheduler::kInvalidEventId;
        uint32_t              mSrcNodeId           = kInvalidNodeId;
        uint32_t              mTargetNodeId        = kInvalidNodeId;
        bool                  mLinkSecurityEnabled = true;
        std::vector<uint8_t>  mData;
        std::vector<uint32_t> mExcludedDstNodeIds;
    };

    enum AckPriority : uint8_t
    {
        kAckPriorityNone,
        kAckPriorityMatch,
        kAckPriorityFilterAllowed,
        kAckPriorityNeighbor,
    };

    struct TimedRxDelivery
    {
        uint32_t             mNodeId                = kInvalidNodeId;
        uint64_t             mNodeResetCount        = 0;
        uint64_t             mNodeDisableCount      = 0;
        uint64_t             mExtInstanceToken      = 0;
        uint64_t             mExtPowerOffCount      = 0;
        int8_t               mRssi                  = 0;
        bool                 mIsExternal            = false;
        bool                 mAckedWithFramePending = false;
        bool                 mHasCustomPsdu         = false;
        std::vector<uint8_t> mPsdu;
        PacketAction         mAction;
    };

    struct PendingThreadIp6Rx
    {
        uint64_t                            mRxInstanceToken = 0;
        uint64_t                            mRxResetCount    = 0;
        PacketImpairment::ThreadIp6Delivery mDelivery;
    };

    struct IcmpEchoResponseContext
    {
        IcmpEchoResponseContext(Node &aNode, uint16_t aIdentifier);

        Node        &mNode;
        uint16_t     mIdentifier;
        bool         mResponseReceived;
        Ip6::Address mExpectedSource;
        bool         mExpectedSourceCheck;
    };

    struct InstantTxGuard
    {
        static InstantTxGuard ForNode(uint32_t      aNodeId,
                                      uint64_t      aResetCount,
                                      uint64_t      aRadioDisableCount,
                                      Radio::TxType aTxType)
        {
            InstantTxGuard guard;

            guard.mIsExternal        = false;
            guard.mNodeId            = aNodeId;
            guard.mToken             = aResetCount;
            guard.mRadioDisableCount = aRadioDisableCount;
            guard.mTxType            = aTxType;

            return guard;
        }

        static InstantTxGuard ForExternal(uint32_t aNodeId, uint64_t aTxToken)
        {
            InstantTxGuard guard;

            guard.mIsExternal = true;
            guard.mNodeId     = aNodeId;
            guard.mToken      = aTxToken;

            return guard;
        }

        bool          mIsExternal        = false;
        uint32_t      mNodeId            = kInvalidNodeId;
        uint64_t      mToken             = 0;
        uint64_t      mRadioDisableCount = 0;
        Radio::TxType mTxType            = Radio::kRegularTx;
    };

    struct InstantAckInfo
    {
        uint32_t mNodeId           = kInvalidNodeId;
        uint64_t mNodeResetCount   = 0;
        uint64_t mNodeDisableCount = 0;
        bool     mFramePending     = false;
        int8_t   mRxRssi           = OT_RADIO_RSSI_INVALID;
        uint32_t mExtNodeId        = kInvalidNodeId;
        uint64_t mExtInstanceToken = 0;
        uint64_t mExtPowerOffCount = 0;
        uint16_t mExtLength        = 0;
        uint8_t  mExtPsdu[Radio::kMaxFrameSize];
    };

    struct TestVar
    {
        String<32> mName;
        String<64> mValue;
    };

    void     InitRandomSeed(void);
    void     DestroyAllNodes(void);
    bool     HasNodeId(uint32_t aNodeId) const;
    Error    AllocateNodeId(uint32_t &aOutNodeId);
    Node    &CreateNodeInternal(uint32_t aNodeId);
    TestVar &NewTestVar(const char *aName);
    void     UpdateLowpanContexts(Node &aNode);

    ExternalNode       *FindExternalNodeById(uint32_t aNodeId);
    const ExternalNode *FindExternalNodeById(uint32_t aNodeId) const;
    void                RegisterExternalNodeInternal(uint32_t                     aNodeId,
                                                     const ExternalNodeConfig    &aConfig,
                                                     const ExternalNodeCallbacks &aCallbacks);
    bool IsExternalTxContextValid(uint32_t aTxNodeId, uint64_t aTxToken, ExternalNode::TxPhase aPhase) const;
    bool IsInstantTxContextValid(const InstantTxGuard &aGuard) const;
    void CancelExternalNodeActivity(ExternalNode &aExtNode);
    void CancelExternalTx(ExternalNode &aExtNode);
    void CancelExternalEnergyScan(ExternalNode &aExtNode);
    void MarkExternalPendingInfraIf(ExternalNode &aExtNode);
    void ClearExternalPendingInfraIf(ExternalNode &aExtNode);
    void ProcessExternalInfraIf(uint32_t aNodeId);
    void AbortPendingAcksFromExternal(ExternalNode &aAckNode);
    void AbortExternalPendingAcksFrom(uint32_t  aAckNodeId,
                                      bool      aAckIsExternal,
                                      uint64_t  aExtInstanceToken,
                                      uint16_t &aPendingAckCount,
                                      uint16_t &aAckOnAirCount);
    bool DeliverInstantToExternalNode(const InstantTxGuard &aTxGuard,
                                      const RadioEndpoint  &aTxEndpoint,
                                      uint32_t              aRxNodeId,
                                      const Radio::Frame   &aTxFrame,
                                      uint8_t               aChannel,
                                      bool                  aAckRequested,
                                      InstantAckInfo       &aAckInfo);
    bool DeliverExternalRadioRxFrame(uint32_t            aRxNodeId,
                                     const Radio::Frame &aRxFrame,
                                     const PacketAction &aAction,
                                     ExternalRadioAck   *aOutAck);
    void CompleteExternalRadioTx(ExternalNode &aExtNode, const ExternalRadioAck *aAck, Error aError);
    void StartExternalTimedRadioTx(ExternalNode &aExtNode);
    void StartExternalTimedTxOnAir(ExternalNode &aExtNode);
    void ScheduleExternalTimedTxAckTimeout(ExternalNode &aExtNode);
    void HandleExternalInstantTx(ExternalNode &aExtNode);
    void HandleExternalTimedTxStart(ExternalNode &aExtNode);
    void HandleExternalTimedTxCcaDone(ExternalNode &aExtNode);
    void HandleExternalTimedTxAirDone(ExternalNode &aExtNode);
    void HandleExternalTimedTxAckStart(ExternalNode &aExtNode);
    void HandleExternalTimedTxAckDone(ExternalNode &aExtNode);
    void HandleExternalTimedTxAckTimeout(ExternalNode &aExtNode);
    void HandleExternalEnergyScanDone(ExternalNode &aExtNode);

    void  ProcessPendingActions(void);
    void  ProcessPendingActions(Node &aNode);
    void  ProcessPendingThreadIp6Rx(void);
    Error HandleThreadIp6Rx(Node &aRxNode, Message &aMessage);
    void  DeliverThreadIp6Packet(const PacketImpairment::ThreadIp6Delivery &aDelivery);
    bool  IsRadioTxContextValid(uint32_t      aTxNodeId,
                                uint64_t      aTxResetCount,
                                uint64_t      aTxRadioDisableCount,
                                Radio::TxType aTxType) const;
    void  ProcessRadioTx(Node &aNode, Radio::Frame &aTxFrame, Radio::TxType aTxType);
    void  StartTimedRadioTx(Node &aNode, Radio::Frame &aTxFrame, Radio::TxType aTxType);
    void  StartTimedTxOnAir(Node &aNode);
    void  ScheduleTimedTxAckTimeout(Node &aNode);
    bool  DeliverTimedRxFrame(const Radio::Frame    &aTxFrame,
                              uint64_t               aSfdTimeUs,
                              const TimedRxDelivery &aDelivery,
                              ExternalRadioAck      *aOutAck = nullptr);
    void  DeliverRadioRxFrame(Node &aRxNode, Radio::Frame &aRxFrame, const PacketAction &aAction);
    void  ScheduleRadioRxDelivery(uint32_t aRxNodeId, const Radio::Frame &aRxFrame, uint64_t aDeliveryTimeUs);
    void  DeliverDeferredRadioRx(const PacketImpairment::RadioRxDelivery &aDelivery);
    bool  ApplyRadioAckImpairment(uint32_t aAckNodeId, uint32_t aTxNodeId, uint8_t aChannel, Radio::Frame &aAckFrame);
    bool  DeliverInstantAck(const InstantTxGuard          &aTxGuard,
                            const RadioEndpoint           &aTxEndpoint,
                            uint8_t                        aChannel,
                            const Radio::Frame            &aTxFrame,
                            const Mac::TxFrame::ParseInfo &aTxFrameInfo,
                            const InstantAckInfo          &aAckInfo,
                            Radio::Frame                  &aOutAckFrame);
    void  DeliverInfraIfPacket(const PacketImpairment::InfraIfDelivery &aDelivery, uint8_t aCopyCount = 1);
    void  DeliverInfraIfPacketToNode(Node &aRxNode, const uint8_t *aBytes, uint16_t aLength, bool aLinkSecurityEnabled);
    void  CompleteRadioTx(Node         &aNode,
                          Radio::Frame &aTxFrame,
                          Radio::TxType aTxType,
                          Radio::Frame *aAckFrame,
                          Error         aError);
    void  NotifyPacketObservers(uint32_t            aSenderId,
                                int8_t              aTxPowerDbm,
                                const Node         *aTxNode,
                                const Radio::Frame &aTxFrame,
                                uint8_t             aChannel,
                                uint64_t            aTimestampUs,
                                uint64_t            aDurationUs,
                                const Mac::Address &aDstAddr,
                                uint16_t            aDstPanId,
                                const Neighbor     *aDstNeighbor);
    void  NotifyAckPacketObservers(uint32_t            aSenderId,
                                   int8_t              aTxPowerDbm,
                                   uint32_t            aDstNodeId,
                                   const Radio::Frame &aAckFrame,
                                   uint8_t             aChannel,
                                   uint64_t            aTimestampUs,
                                   uint64_t            aDurationUs);
    Error GenerateAckFrame(Node                          &aAckNode,
                           const Radio::Frame            &aTxFrame,
                           const Mac::TxFrame::ParseInfo &aTxFrameInfo,
                           bool                           aAckFramePending,
                           int8_t                         aAckRxRssi,
                           Radio::Frame                  &aAckFrame);
    void  ProcessInfraIf(Node &aNode);
    void  DispatchInfraIfPacket(uint32_t           aSrcNodeId,
                                const Ip6::Header &aHeader,
                                const uint8_t     *aBytes,
                                uint16_t           aLength,
                                bool               aLinkSecurityEnabled);
    bool  DeliverInfraIfPacketDirect(uint32_t                     aSrcNodeId,
                                     uint32_t                     aTargetNodeId,
                                     bool                         aLinkSecurityEnabled,
                                     const uint8_t               *aBytes,
                                     uint16_t                     aLength,
                                     const std::vector<uint32_t> *aExcludedDstNodeIds = nullptr,
                                     uint8_t                      aCopyCount          = 1);
    bool  ShouldBypassInfraIfLinkModel(uint32_t aSrcNodeId, const uint8_t *aBytes, uint16_t aLength) const;
    void  SubmitInfraIfLinkDelivery(uint32_t                     aSrcNodeId,
                                    uint32_t                     aTargetNodeId,
                                    bool                         aLinkSecurityEnabled,
                                    const uint8_t               *aBytes,
                                    uint16_t                     aLength,
                                    const std::vector<uint32_t> *aExcludedDstNodeIds = nullptr);
    void  CancelPendingInfraIfDeliveriesForTarget(uint32_t aNodeId);
    void  HandleInfraIfDelivery(ScheduledInfraIfDelivery &aDelivery);
    void  HandleScheduledTx(Node &aNode);
    void  HandleEnergyScanDone(Node &aNode);
    void  HandleTimedTxCcaDone(Node &aNode);
    void  HandleTimedTxAirDone(Node &aNode);
    void  HandleTimedTxAckStart(Node &aNode);
    void  HandleTimedTxAckDone(Node &aNode);
    void  HandleTimedTxAckTimeout(Node &aNode);

    static bool          IsValidNodeId(uint32_t aNodeId);
    static uint32_t      NextValidNodeId(uint32_t aNodeId);
    static Radio::Frame &GetTimedTxFrame(Node &aNode, Radio::TxType aTxType);
    static void          HandleAlarmMilli(void *aContext);
    static void          HandleAlarmMicro(void *aContext);
    static void          HandleScheduledTx(void *aContext);
    static void          HandleEnergyScanDone(void *aContext);
    static void          HandleTimedTxCcaDone(void *aContext);
    static void          HandleTimedTxAirDone(void *aContext);
    static void          HandleTimedTxAckStart(void *aContext);
    static void          HandleTimedTxAckDone(void *aContext);
    static void          HandleTimedTxAckTimeout(void *aContext);
    static void          HandleInfraIfDelivery(void *aContext);
    static void          HandleExternalInstantTx(void *aContext);
    static void          HandleExternalTimedTxStart(void *aContext);
    static void          HandleExternalTimedTxCcaDone(void *aContext);
    static void          HandleExternalTimedTxAirDone(void *aContext);
    static void          HandleExternalTimedTxAckStart(void *aContext);
    static void          HandleExternalTimedTxAckDone(void *aContext);
    static void          HandleExternalTimedTxAckTimeout(void *aContext);
    static void          HandleExternalEnergyScanDone(void *aContext);
    static Error         HandleThreadIp6Rx(Message &aMessage, void *aContext);

    static AckPriority DetermineAckPriority(const Node &aTxNode, const Node &aRxNode, const Neighbor *aDstNeighbor);

    static void HandleIcmpResponse(void                *aContext,
                                   otMessage           *aMessage,
                                   const otMessageInfo *aMessageInfo,
                                   const otIcmp6Header *aIcmpHeader);

    static Core *sCore;

    OwningList<Node>                                            mNodes;
    std::unordered_map<uint32_t, Node *>                        mNodesById;
    std::unordered_map<uint32_t, std::unique_ptr<ExternalNode>> mExternalNodes;
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    std::unordered_multimap<uint64_t, Node *> mNodesByExtAddr;
#endif
    SpatialIndex                                 mSpatialIndex;
    std::vector<uint32_t>                        mTxCandidates;
    Pcap                                         mPcap;
    ReplayRecorder                               mReplay;
    Prng                                         mPrng;
    RadioModel                                   mRadioModel;
    KpiTracker                                   mKpiTracker;
    InfraIfLinkModel                             mInfraIfLinkModel;
    Scheduler                                    mScheduler;
    PacketImpairment                             mImpairment;
    std::map<uint64_t, ScheduledInfraIfDelivery> mPendingInfraIfDeliveries;
    std::deque<Node *>                           mPendingActionNodes;
    std::deque<uint32_t>                         mPendingExternalInfraIfNodes;
    std::deque<PendingThreadIp6Rx>               mPendingThreadIp6Rx;
    Array<NetworkKey, 16>                        mNetworkKeys;
    Array<TestVar, 128>                          mTestVars;
    Ip6::Prefix                                  mLowpanContexts[16];
    uint32_t                                     mCurNodeId;
    uint64_t                                     mResetCount;
    uint64_t                                     mNextNodeInstanceToken;
    uint64_t                                     mNextExternalInstanceToken;
    uint64_t                                     mNextExternalTxToken;
    uint32_t                                     mNextKeyRefIndex;
    bool                                         mSaveNodeLogs;
    bool                                         mLogToStdout;
    bool                                         mNotifyingLogOutput;
    uint64_t                                     mRandomSeed;
    uint64_t                                     mNow;
    uint64_t                                     mNextInfraIfDeliveryId;

    LinkedList<Observer> mObservers;
    Observer            *mNextLogObserver;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_CORE_HPP_
