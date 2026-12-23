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

#ifndef OT_NEXUS_PLATFORM_NEXUS_IMPAIRMENT_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_IMPAIRMENT_HPP_

#include "openthread-core-config.h"

#include <memory>
#include <stdint.h>
#include <unordered_map>
#include <vector>

#include "nexus_scheduler.hpp"
#include "nexus_utils.hpp"
#include "common/callback.hpp"
#include "common/message.hpp"
#include "thread/thread_link_info.hpp"

namespace ot {
namespace Nexus {

/**
 * Describes the deterministic impairment action to apply to a packet or radio frame.
 *
 * When `mDrop` is `true`, the packet or frame is discarded and neither primary nor duplicate delivery occurs.
 * Otherwise, the primary copy is delivered at `now + mDelayUs` (immediately when `mDelayUs == 0`), and if
 * `mDuplicate` is `true`, a second copy is delivered at `now + mDelayUs + mDuplicateDelayUs` (immediately after the
 * primary delivery when both `mDelayUs` and `mDuplicateDelayUs` are `0`).
 */
struct PacketAction
{
    bool     mDrop             = false; ///< `true` to drop the packet (no primary or duplicate delivery).
    uint64_t mDelayUs          = 0;     ///< Delivery delay in microseconds from current time (`0` = immediate).
    bool     mDuplicate        = false; ///< `true` to deliver a second copy of the packet.
    uint64_t mDuplicateDelayUs = 0;     ///< Additional delay in microseconds after primary delivery for the duplicate.
};

/**
 * Provides metadata for an infrastructure-interface IPv6 packet passed to `InfraIfImpairmentHook`.
 */
struct InfraIfPacketInfo
{
    uint32_t mSrcNodeId = kInvalidNodeId; ///< Source node ID.
    uint32_t mDstNodeId =
        kInvalidNodeId; ///< Specific target node ID, or `kBroadcastNodeId` (`0xffff`) for multicast/broadcast.
};

/**
 * Callback invoked on each infrastructure-interface IPv6 packet transmission before delivery.
 *
 * The hook may inspect or mutate @p aPacket in-place and configure @p aAction to drop, delay, reorder, or duplicate
 * delivery. If @p aAction.mDrop is `true`, or if @p aPacket is resized to empty or exceeds `65535` bytes, the packet
 * is dropped and no duplicate is scheduled.
 *
 * @param[in]     aInfo     Packet source and destination node metadata.
 * @param[in,out] aPacket   Raw IPv6 packet bytes, which may be mutated in-place.
 * @param[in,out] aAction   Impairment action initialized to pass-through defaults.
 * @param[in]     aContext  Opaque user context registered with the hook.
 */
using InfraIfImpairmentHook = void (*)(const InfraIfPacketInfo &aInfo,
                                       std::vector<uint8_t>    &aPacket,
                                       PacketAction            &aAction,
                                       void                    *aContext);

/**
 * Provides metadata for an IEEE 802.15.4 radio frame passed to `RadioImpairmentHook`.
 */
struct RadioPacketInfo
{
    uint32_t mTxNodeId = kInvalidNodeId; ///< Transmitting node ID (or ACK sender ID when `mIsAck` is `true`).
    uint32_t mRxNodeId = kInvalidNodeId; ///< Receiving node ID (or original TX node ID when `mIsAck` is `true`).
    uint8_t  mChannel  = 0;              ///< IEEE 802.15.4 radio channel.
    int8_t   mRssi     = 0;              ///< Received signal strength indicator in dBm.
    bool     mIsAck    = false;          ///< `true` if this is an Imm-ACK/Enh-ACK being delivered back to the TX node.
};

/**
 * Callback invoked on each IEEE 802.15.4 radio frame reception and ACK delivery before handing off to the node.
 *
 * The hook may inspect or mutate @p aPsdu in-place and configure @p aAction. If @p aAction.mDrop is `true`, or if
 * @p aPsdu is empty or exceeds `OT_RADIO_FRAME_MAX_SIZE`, the frame is dropped (for non-ACK frames, the dropped
 * receiver does not generate an ACK; for ACKs, the transmitter receives `kErrorNoAck`).
 *
 * Delay (`mDelayUs`) and duplication (`mDuplicate`, `mDuplicateDelayUs`) apply only to non-ACK frames
 * (`!aInfo.mIsAck`). For ACK frames (`aInfo.mIsAck == true`), only `mDrop` and in-place @p aPsdu mutation apply
 * because ACK delivery is coupled directly to `TxDone` completion.
 *
 * @param[in]     aInfo     Radio frame link metadata.
 * @param[in,out] aPsdu     Raw IEEE 802.15.4 PSDU bytes, which may be mutated in-place.
 * @param[in,out] aAction   Impairment action initialized to pass-through defaults.
 * @param[in]     aContext  Opaque user context registered with the hook.
 */
using RadioImpairmentHook = void (*)(const RadioPacketInfo &aInfo,
                                     std::vector<uint8_t>  &aPsdu,
                                     PacketAction          &aAction,
                                     void                  *aContext);

/**
 * Provides metadata for an inbound Thread-netif IPv6 datagram passed to `ThreadIp6ImpairmentHook`.
 */
struct ThreadIp6PacketInfo
{
    uint32_t mRxNodeId = kInvalidNodeId; ///< Receiving node ID.
};

/**
 * Callback invoked on each inbound Thread-netif IPv6 datagram before `Ip6::Ip6::HandleDatagram()` processes it.
 *
 * The hook may inspect or mutate @p aPacket in-place and configure @p aAction to drop, delay, reorder, or duplicate
 * delivery. If @p aAction.mDrop is `true`, or if @p aPacket is resized to empty or exceeds `65535` bytes, the datagram
 * is dropped and no duplicate is scheduled.
 *
 * @param[in]     aInfo     Packet receiving node metadata.
 * @param[in,out] aPacket   Raw IPv6 datagram bytes, which may be mutated in-place.
 * @param[in,out] aAction   Impairment action initialized to pass-through defaults.
 * @param[in]     aContext  Opaque user context registered with the hook.
 */
using ThreadIp6ImpairmentHook = void (*)(const ThreadIp6PacketInfo &aInfo,
                                         std::vector<uint8_t>      &aPacket,
                                         PacketAction              &aAction,
                                         void                      *aContext);

/**
 * Manages opt-in packet impairment hooks and scheduled delayed or duplicated deliveries.
 */
class PacketImpairment
{
public:
    /**
     * Holds a deferred infrastructure-interface packet delivery.
     */
    struct InfraIfDelivery
    {
        uint32_t              mSrcNodeId           = kInvalidNodeId; ///< Source node ID.
        uint32_t              mDstNodeId           = kInvalidNodeId; ///< Target node ID, or `kBroadcastNodeId`.
        bool                  mLinkSecurityEnabled = true; ///< Link security flag preserved from the source message.
        std::vector<uint8_t>  mPacket;                     ///< Raw IPv6 packet bytes.
        std::vector<uint32_t> mExcludedDstNodeIds;         ///< Node IDs canceled after scheduling a broadcast delivery.
    };

    /**
     * Holds a deferred IEEE 802.15.4 radio RX frame delivery.
     */
    struct RadioRxDelivery
    {
        uint32_t             mRxNodeId              = kInvalidNodeId; ///< Target receiving node ID.
        uint8_t              mChannel               = 0;              ///< IEEE 802.15.4 channel.
        uint8_t              mRadioType             = 0;              ///< OpenThread radio link type.
        int8_t               mRssi                  = 0;              ///< Received RSSI in dBm.
        uint8_t              mLqi                   = 0;              ///< Received LQI.
        bool                 mAckedWithFramePending = false;          ///< Frame Pending bit sent in ACK.
        uint64_t             mTimestampUs           = 0; ///< Frame SFD reception timestamp in microseconds.
        std::vector<uint8_t> mPsdu;                      ///< Raw IEEE 802.15.4 PSDU bytes.
    };

    /**
     * Holds a deferred inbound Thread-netif IPv6 datagram delivery.
     */
    struct ThreadIp6Delivery
    {
        uint32_t          mRxNodeId            = kInvalidNodeId;           ///< Target receiving node ID.
        bool              mLinkSecurityEnabled = true;                     ///< Preserved link security flag.
        bool              mMulticastLoop       = false;                    ///< Preserved multicast loop flag.
        Message::Priority mPriority            = Message::kPriorityNormal; ///< Preserved message priority.
        bool              mHasLinkInfo         = false;                    ///< Whether `mLinkInfo` is valid.
        ThreadLinkInfo    mLinkInfo{};                                     ///< Preserved Thread link metadata.
#if OPENTHREAD_CONFIG_MULTI_RADIO
        bool mIsRadioTypeSet = false; ///< Whether message radio type is set.
#endif
        std::vector<uint8_t> mPacket; ///< Raw IPv6 datagram bytes.
    };

    /**
     * Initializes the impairment manager with no hooks installed.
     */
    PacketImpairment(void) = default;

    /**
     * Sets or clears the infrastructure-interface packet impairment hook.
     *
     * @param[in] aHook     The hook callback, or `nullptr` to disable.
     * @param[in] aContext  Opaque user context passed to @p aHook.
     */
    void SetInfraIfHook(InfraIfImpairmentHook aHook, void *aContext = nullptr) { mInfraIfHook.Set(aHook, aContext); }

    /**
     * Sets or clears the IEEE 802.15.4 radio impairment hook.
     *
     * @param[in] aHook     The hook callback, or `nullptr` to disable.
     * @param[in] aContext  Opaque user context passed to @p aHook.
     */
    void SetRadioHook(RadioImpairmentHook aHook, void *aContext = nullptr) { mRadioHook.Set(aHook, aContext); }

    /**
     * Sets or clears the inbound Thread-netif IPv6 datagram impairment hook.
     *
     * @param[in] aHook     The hook callback, or `nullptr` to disable.
     * @param[in] aContext  Opaque user context passed to @p aHook.
     */
    void SetThreadIp6Hook(ThreadIp6ImpairmentHook aHook, void *aContext = nullptr)
    {
        mThreadIp6Hook.Set(aHook, aContext);
    }

    /**
     * Indicates whether an infrastructure-interface impairment hook is installed.
     *
     * @retval TRUE   An infrastructure-interface impairment hook is installed.
     * @retval FALSE  No infrastructure-interface impairment hook is installed.
     */
    bool HasInfraIfHook(void) const { return mInfraIfHook.IsSet(); }

    /**
     * Indicates whether a radio impairment hook is installed.
     *
     * @retval TRUE   A radio impairment hook is installed.
     * @retval FALSE  No radio impairment hook is installed.
     */
    bool HasRadioHook(void) const { return mRadioHook.IsSet(); }

    /**
     * Indicates whether an inbound Thread-netif IPv6 impairment hook is installed.
     *
     * @retval TRUE   A Thread IPv6 impairment hook is installed.
     * @retval FALSE  No Thread IPv6 impairment hook is installed.
     */
    bool HasThreadIp6Hook(void) const { return mThreadIp6Hook.IsSet(); }

    /**
     * Invokes the installed infrastructure-interface impairment hook.
     *
     * @param[in]     aInfo    Packet metadata.
     * @param[in,out] aPacket  Raw IPv6 packet bytes.
     * @param[in,out] aAction  Impairment action populated by the hook.
     */
    void InvokeInfraIfHook(const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction) const;

    /**
     * Invokes the installed radio impairment hook.
     *
     * @param[in]     aInfo    Radio frame metadata.
     * @param[in,out] aPsdu    Raw PSDU bytes.
     * @param[in,out] aAction  Impairment action populated by the hook.
     */
    void InvokeRadioHook(const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction) const;

    /**
     * Invokes the installed Thread-netif IPv6 impairment hook.
     *
     * @param[in]     aInfo    Packet metadata.
     * @param[in,out] aPacket  Raw IPv6 datagram bytes.
     * @param[in,out] aAction  Impairment action populated by the hook.
     */
    void InvokeThreadIp6Hook(const ThreadIp6PacketInfo &aInfo,
                             std::vector<uint8_t>      &aPacket,
                             PacketAction              &aAction) const;

    /**
     * Schedules a deferred infrastructure-interface packet delivery on @p aScheduler.
     *
     * @param[in] aScheduler            The discrete-event scheduler.
     * @param[in] aDeliveryTimeUs       Target delivery timestamp in microseconds.
     * @param[in] aSrcNodeId            Source node ID.
     * @param[in] aDstNodeId            Destination node ID, or `kBroadcastNodeId`.
     * @param[in] aLinkSecurityEnabled  Link security flag preserved from the source message.
     * @param[in] aPacket               Raw IPv6 packet bytes to deliver.
     */
    void ScheduleInfraIfDelivery(Scheduler           &aScheduler,
                                 uint64_t             aDeliveryTimeUs,
                                 uint32_t             aSrcNodeId,
                                 uint32_t             aDstNodeId,
                                 bool                 aLinkSecurityEnabled,
                                 std::vector<uint8_t> aPacket);

    /**
     * Schedules a deferred IEEE 802.15.4 radio RX frame delivery on @p aScheduler.
     *
     * @param[in] aScheduler       The discrete-event scheduler.
     * @param[in] aDeliveryTimeUs  Target delivery timestamp in microseconds.
     * @param[in] aDelivery        Radio RX delivery metadata and PSDU bytes.
     */
    void ScheduleRadioRxDelivery(Scheduler &aScheduler, uint64_t aDeliveryTimeUs, RadioRxDelivery aDelivery);

    /**
     * Schedules a deferred inbound Thread-netif IPv6 datagram delivery on @p aScheduler.
     *
     * @param[in] aScheduler       The discrete-event scheduler.
     * @param[in] aDeliveryTimeUs  Target delivery timestamp in microseconds.
     * @param[in] aDelivery        Thread IPv6 delivery metadata and raw IPv6 bytes.
     */
    void ScheduleThreadIp6Delivery(Scheduler &aScheduler, uint64_t aDeliveryTimeUs, ThreadIp6Delivery aDelivery);

    /**
     * Cancels all pending deferred infrastructure-interface deliveries targeting @p aNodeId.
     *
     * For unicast infrastructure-interface deliveries targeting @p aNodeId, the scheduled events are canceled and
     * removed immediately. For pending broadcast infrastructure-interface deliveries, @p aNodeId is excluded so it
     * does not receive stale packets even if re-enabled or powered back on before delivery.
     *
     * @param[in] aScheduler  The discrete-event scheduler.
     * @param[in] aNodeId     The node ID whose pending infrastructure-interface deliveries should be canceled.
     */
    void CancelInfraIfForNode(Scheduler &aScheduler, uint32_t aNodeId);

    /**
     * Cancels all pending deferred deliveries targeting @p aNodeId.
     *
     * For unicast infrastructure-interface deliveries, radio RX deliveries, and Thread IPv6 deliveries targeting
     * @p aNodeId, the scheduled events are canceled and removed immediately. For pending broadcast
     * infrastructure-interface deliveries, @p aNodeId is excluded so it does not receive stale packets even if powered
     * back on before delivery.
     *
     * @param[in] aScheduler  The discrete-event scheduler.
     * @param[in] aNodeId     The node ID being removed, reset, or powered off.
     */
    void CancelForNode(Scheduler &aScheduler, uint32_t aNodeId);

    /**
     * Cancels and removes all pending deferred impairment deliveries.
     *
     * @param[in] aScheduler  The discrete-event scheduler.
     */
    void CancelAll(Scheduler &aScheduler);

    /**
     * Clears installed hooks and cancels all pending deferred impairment deliveries.
     *
     * @param[in] aScheduler  The discrete-event scheduler.
     */
    void Reset(Scheduler &aScheduler);

    /**
     * Adds a microsecond delay to a base timestamp with saturation at `UINT64_MAX`.
     *
     * @param[in] aBaseUs   The base simulation timestamp in microseconds.
     * @param[in] aDelayUs  The delay to add in microseconds.
     *
     * @returns The saturated sum `aBaseUs + aDelayUs`.
     */
    static uint64_t AddDelayUs(uint64_t aBaseUs, uint64_t aDelayUs);

private:
    struct PendingInfraIfEvent
    {
        PacketImpairment  *mOwner   = nullptr;
        Scheduler::EventId mEventId = Scheduler::kInvalidEventId;
        InfraIfDelivery    mDelivery;
    };

    struct PendingRadioRxEvent
    {
        PacketImpairment  *mOwner   = nullptr;
        Scheduler::EventId mEventId = Scheduler::kInvalidEventId;
        RadioRxDelivery    mDelivery;
    };

    struct PendingThreadIp6Event
    {
        PacketImpairment  *mOwner   = nullptr;
        Scheduler::EventId mEventId = Scheduler::kInvalidEventId;
        ThreadIp6Delivery  mDelivery;
    };

    static void HandleInfraIfEvent(void *aContext);
    static void HandleRadioRxEvent(void *aContext);
    static void HandleThreadIp6Event(void *aContext);

    void HandleInfraIfEvent(PendingInfraIfEvent *aEvent);
    void HandleRadioRxEvent(PendingRadioRxEvent *aEvent);
    void HandleThreadIp6Event(PendingThreadIp6Event *aEvent);

    Callback<InfraIfImpairmentHook>                                                     mInfraIfHook;
    Callback<RadioImpairmentHook>                                                       mRadioHook;
    Callback<ThreadIp6ImpairmentHook>                                                   mThreadIp6Hook;
    std::unordered_map<PendingInfraIfEvent *, std::unique_ptr<PendingInfraIfEvent>>     mPendingInfraIfEvents;
    std::unordered_map<PendingRadioRxEvent *, std::unique_ptr<PendingRadioRxEvent>>     mPendingRadioRxEvents;
    std::unordered_map<PendingThreadIp6Event *, std::unique_ptr<PendingThreadIp6Event>> mPendingThreadIp6Events;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_IMPAIRMENT_HPP_
