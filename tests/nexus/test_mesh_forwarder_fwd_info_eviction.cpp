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

#include <stdio.h>

#include <openthread/platform/radio.h>

#include "net/checksum.hpp"
#include "net/ip6_headers.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "thread/message_framer.hpp"

namespace ot {
namespace Nexus {

#if OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_ENABLE

static constexpr uint16_t kFwdInfoEntries =
    OT_MAX(OPENTHREAD_CONFIG_NUM_FRAGMENT_PRIORITY_ENTRIES,
           OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_FRAG_TAG_ENTRY_LIST_SIZE);

static constexpr uint16_t kUdpPort         = 12345;
static constexpr uint16_t kFragPayloadSize = 160;
static constexpr uint16_t kDelayScanMsec   = OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_MARK_ECN_INTERVAL + 100;

static void HandleEnergyScanResult(otEnergyScanResult *aResult, void *aContext)
{
    OT_UNUSED_VARIABLE(aResult);
    OT_UNUSED_VARIABLE(aContext);
}

static Message *BuildUdpMessage(Node               &aOwner,
                                const Ip6::Address &aSource,
                                const Ip6::Address &aDestination,
                                uint16_t            aPayloadLength,
                                Message::Priority   aPriority)
{
    Message       *message;
    Ip6::Header    ip6Header;
    Ip6::UdpHeader udpHeader;
    uint8_t        payload[kFragPayloadSize];
    uint16_t       copyLen;
    uint16_t       remaining;

    message = aOwner.Get<MessagePool>().Allocate(Message::kTypeIp6);
    VerifyOrQuit(message != nullptr);

    ip6Header.InitVersionTrafficClassFlow();

    if (aPriority == Message::kPriorityHigh)
    {
        ip6Header.SetDscp(Ip6::kDscpCs4);
    }

    ip6Header.SetPayloadLength(static_cast<uint16_t>(sizeof(Ip6::UdpHeader) + aPayloadLength));
    ip6Header.SetNextHeader(Ip6::kProtoUdp);
    ip6Header.SetHopLimit(Ip6::kDefaultHopLimit);
    ip6Header.SetSource(aSource);
    ip6Header.SetDestination(aDestination);

    udpHeader.Clear();
    udpHeader.SetSourcePort(kUdpPort);
    udpHeader.SetDestinationPort(kUdpPort);
    udpHeader.SetLength(static_cast<uint16_t>(sizeof(Ip6::UdpHeader) + aPayloadLength));
    udpHeader.SetChecksum(0);

    SuccessOrQuit(message->Append(ip6Header));
    SuccessOrQuit(message->Append(udpHeader));

    memset(payload, 0xab, sizeof(payload));
    remaining = aPayloadLength;

    while (remaining > 0)
    {
        copyLen = (remaining < sizeof(payload)) ? remaining : sizeof(payload);
        SuccessOrQuit(message->AppendBytes(payload, copyLen));
        remaining -= copyLen;
    }

    message->SetOffset(sizeof(Ip6::Header));
    Checksum::UpdateMessageChecksum(*message, aSource, aDestination, Ip6::kProtoUdp);
    message->SetOffset(0);
    message->SetLinkSecurityEnabled(true);
    SuccessOrQuit(message->SetPriority(aPriority));

    return message;
}

static uint16_t DeliverMeshFragment(Node                 &aOrigin,
                                    Node                 &aRelay,
                                    Message              &aMessage,
                                    const Mac::Addresses &aMacAddrs,
                                    uint16_t              aMeshSource,
                                    uint16_t              aMeshDest)
{
    Radio::Frame frame;
    uint16_t     nextOffset;

    nextOffset = aOrigin.Get<MessageFramer>().PrepareFrame(frame, aMessage, aMacAddrs, /* aAddMeshHeader */ true,
                                                           aMeshSource, aMeshDest);
    VerifyOrQuit(nextOffset > aMessage.GetOffset());

    SuccessOrQuit(otMacFrameProcessTxSfd(&frame, Core::Get().GetNowMicro64(), &aOrigin.mRadio.mRadioContext));
    frame.UpdateFcs();

    {
        Radio::Frame rxFrame(frame);

        rxFrame.mInfo.mRxInfo.mTimestamp = Core::Get().GetNowMicro64();
        rxFrame.mInfo.mRxInfo.mRssi      = -20;
        rxFrame.mInfo.mRxInfo.mLqi       = 255;
        otPlatRadioReceiveDone(&aRelay.GetInstance(), &rxFrame, kErrorNone);
    }

    return nextOffset;
}

static void DelayQueuedForwardedFragments(Node &aRelay, Node &aOrigin)
{
    const Ip6::Address &relayRloc  = aRelay.Get<Mle::Mle>().GetMeshLocalRloc();
    const Ip6::Address &originRloc = aOrigin.Get<Mle::Mle>().GetMeshLocalRloc();
    uint32_t            channelMask;
    Message            *dummy;

    // Enqueue one high-priority locally originated message to `aOrigin` ahead
    // of the queued normal-priority forwarded fragments, then start an energy
    // scan for `kDelayScanMsec` (> `kTimeInQueueMarkEcn`). While the MAC is
    // busy scanning, `MeshForwarder` selects `dummy` first and defers its TX
    // until the scan completes, leaving the forwarded fragments to age in the
    // send queue and be dropped by delay-aware queue management.

    dummy = BuildUdpMessage(aRelay, relayRloc, originRloc, 20, Message::kPriorityHigh);
    SuccessOrQuit(aRelay.Get<Ip6::Ip6>().SendRaw(OwnedPtr<Message>(dummy)));

    channelMask = 1UL << aRelay.Get<Mac::Mac>().GetPanChannel();
    SuccessOrQuit(aRelay.Get<Mac::Mac>().EnergyScan(channelMask, kDelayScanMsec, HandleEnergyScanResult, nullptr));
}

static void SetupTopology(Core &aNexus, Node *&aOrigin, Node *&aRelay, Node *&aDest)
{
    aOrigin = &aNexus.CreateNode();
    aRelay  = &aNexus.CreateNode();
    aDest   = &aNexus.CreateNode();

    aOrigin->SetName("origin");
    aRelay->SetName("relay");
    aDest->SetName("dest");

    aOrigin->AllowList(*aRelay);
    aRelay->AllowList(*aOrigin);
    aRelay->AllowList(*aDest);
    aDest->AllowList(*aRelay);

    aNexus.AdvanceTime(0);

    aOrigin->Form();
    aNexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(aOrigin->Get<Mle::Mle>().IsLeader());

    aRelay->Join(*aOrigin);
    aNexus.AdvanceTime(200 * 1000);
    VerifyOrQuit(aRelay->Get<Mle::Mle>().IsRouter());

    aDest->Join(*aRelay);
    aNexus.AdvanceTime(200 * 1000);
    VerifyOrQuit(aDest->Get<Mle::Mle>().IsRouter());
}

void TestEvictNonDroppedBeforeDropped(void)
{
    Core           nexus;
    Node          *origin;
    Node          *relay;
    Node          *dest;
    Mac::Addresses macAddrs;
    uint16_t       originRloc16;
    uint16_t       destRloc16;
    Message       *droppedMsg;
    uint16_t       droppedNextOffset;
    uint32_t       destRxUnicast;

    Log("---------------------------------------------------------------------------------------");
    Log("TestEvictNonDroppedBeforeDropped()");

    SetupTopology(nexus, origin, relay, dest);

    originRloc16 = origin->Get<Mle::Mle>().GetRloc16();
    destRloc16   = dest->Get<Mle::Mle>().GetRloc16();
    macAddrs.mSource.SetShort(originRloc16);
    macAddrs.mDestination.SetShort(relay->Get<Mle::Mle>().GetRloc16());

    // 1. Create one `ShouldDrop` entry on `relay` by delaying its fragment 1
    //    past `kTimeInQueueMarkEcn`.

    droppedMsg = BuildUdpMessage(*origin, origin->Get<Mle::Mle>().GetMeshLocalRloc(),
                                 dest->Get<Mle::Mle>().GetMeshLocalRloc(), kFragPayloadSize, Message::kPriorityNormal);

    destRxUnicast     = dest->Get<Mac::Mac>().GetCounters().mRxUnicast;
    droppedNextOffset = DeliverMeshFragment(*origin, *relay, *droppedMsg, macAddrs, originRloc16, destRloc16);
    VerifyOrQuit(droppedNextOffset < droppedMsg->GetLength());
    droppedMsg->SetOffset(droppedNextOffset);

    DelayQueuedForwardedFragments(*relay, *origin);
    nexus.AdvanceTime(kDelayScanMsec + 200);
    VerifyOrQuit(dest->Get<Mac::Mac>().GetCounters().mRxUnicast == destRxUnicast);

    // 2. Age the `ShouldDrop` entry by 5 seconds so it is strictly older than
    //    the non-dropped entries added next.

    nexus.AdvanceTime(5 * 1000);

    // 3. Fill the remaining `kFwdInfoEntries - 1` slots with non-dropped
    //    incomplete fragmented datagrams (fragment 1 only, forwarded to `dest`).

    for (uint16_t i = 0; i < kFwdInfoEntries - 1; i++)
    {
        Message *msg =
            BuildUdpMessage(*origin, origin->Get<Mle::Mle>().GetMeshLocalRloc(),
                            dest->Get<Mle::Mle>().GetMeshLocalRloc(), kFragPayloadSize, Message::kPriorityNormal);

        destRxUnicast = dest->Get<Mac::Mac>().GetCounters().mRxUnicast;
        DeliverMeshFragment(*origin, *relay, *msg, macAddrs, originRloc16, destRloc16);
        msg->Free();

        nexus.AdvanceTime(100);
        VerifyOrQuit(dest->Get<Mac::Mac>().GetCounters().mRxUnicast == destRxUnicast + 1);
    }

    // 4. Deliver one more new fragmented datagram when the array is full.
    //    Eviction must evict a non-dropped entry and retain the older
    //    `ShouldDrop` entry.

    {
        Message *extraMsg =
            BuildUdpMessage(*origin, origin->Get<Mle::Mle>().GetMeshLocalRloc(),
                            dest->Get<Mle::Mle>().GetMeshLocalRloc(), kFragPayloadSize, Message::kPriorityNormal);

        destRxUnicast = dest->Get<Mac::Mac>().GetCounters().mRxUnicast;
        DeliverMeshFragment(*origin, *relay, *extraMsg, macAddrs, originRloc16, destRloc16);
        extraMsg->Free();

        nexus.AdvanceTime(100);
        VerifyOrQuit(dest->Get<Mac::Mac>().GetCounters().mRxUnicast == destRxUnicast + 1);
    }

    // 5. Deliver fragment 2 of `droppedMsg`: it must still be dropped by
    //    `relay` (not forwarded to `dest`), confirming the `ShouldDrop` entry
    //    was preserved.

    destRxUnicast = dest->Get<Mac::Mac>().GetCounters().mRxUnicast;
    DeliverMeshFragment(*origin, *relay, *droppedMsg, macAddrs, originRloc16, destRloc16);
    droppedMsg->Free();

    nexus.AdvanceTime(100);
    VerifyOrQuit(dest->Get<Mac::Mac>().GetCounters().mRxUnicast == destRxUnicast);
}

void TestEvictOldestDroppedWhenAllDropped(void)
{
    Core           nexus;
    Node          *origin;
    Node          *relay;
    Node          *dest;
    Mac::Addresses macAddrs;
    uint16_t       originRloc16;
    uint16_t       destRloc16;
    Message       *oldestMsg;
    Message       *newerMsg;
    uint16_t       nextOffset;
    uint32_t       destRxUnicast;

    Log("---------------------------------------------------------------------------------------");
    Log("TestEvictOldestDroppedWhenAllDropped()");

    SetupTopology(nexus, origin, relay, dest);

    originRloc16 = origin->Get<Mle::Mle>().GetRloc16();
    destRloc16   = dest->Get<Mle::Mle>().GetRloc16();
    macAddrs.mSource.SetShort(originRloc16);
    macAddrs.mDestination.SetShort(relay->Get<Mle::Mle>().GetRloc16());

    // 1. Create the oldest `ShouldDrop` entry (`oldestMsg`).

    oldestMsg = BuildUdpMessage(*origin, origin->Get<Mle::Mle>().GetMeshLocalRloc(),
                                dest->Get<Mle::Mle>().GetMeshLocalRloc(), kFragPayloadSize, Message::kPriorityNormal);

    destRxUnicast = dest->Get<Mac::Mac>().GetCounters().mRxUnicast;
    nextOffset    = DeliverMeshFragment(*origin, *relay, *oldestMsg, macAddrs, originRloc16, destRloc16);
    VerifyOrQuit(nextOffset < oldestMsg->GetLength());
    oldestMsg->SetOffset(nextOffset);

    DelayQueuedForwardedFragments(*relay, *origin);
    nexus.AdvanceTime(kDelayScanMsec + 200);
    VerifyOrQuit(dest->Get<Mac::Mac>().GetCounters().mRxUnicast == destRxUnicast);

    // 2. Age `oldestMsg` by 5 seconds before adding the remaining dropped entries.

    nexus.AdvanceTime(5 * 1000);

    // 3. Fill the remaining `kFwdInfoEntries - 1` slots with newer `ShouldDrop`
    //    entries (retaining `newerMsg` to verify it is not evicted).

    newerMsg      = nullptr;
    destRxUnicast = dest->Get<Mac::Mac>().GetCounters().mRxUnicast;

    for (uint16_t i = 0; i < kFwdInfoEntries - 1; i++)
    {
        Message *msg =
            BuildUdpMessage(*origin, origin->Get<Mle::Mle>().GetMeshLocalRloc(),
                            dest->Get<Mle::Mle>().GetMeshLocalRloc(), kFragPayloadSize, Message::kPriorityNormal);

        nextOffset = DeliverMeshFragment(*origin, *relay, *msg, macAddrs, originRloc16, destRloc16);
        VerifyOrQuit(nextOffset < msg->GetLength());

        if (i == 0)
        {
            msg->SetOffset(nextOffset);
            newerMsg = msg;
        }
        else
        {
            msg->Free();
        }
    }

    DelayQueuedForwardedFragments(*relay, *origin);
    nexus.AdvanceTime(kDelayScanMsec + 200);
    VerifyOrQuit(dest->Get<Mac::Mac>().GetCounters().mRxUnicast == destRxUnicast);
    VerifyOrQuit(newerMsg != nullptr);

    // 4. Deliver one more new fragmented datagram when all entries are marked
    //    `ShouldDrop`. Eviction must fall back to evicting `oldestMsg`.

    {
        Message *extraMsg =
            BuildUdpMessage(*origin, origin->Get<Mle::Mle>().GetMeshLocalRloc(),
                            dest->Get<Mle::Mle>().GetMeshLocalRloc(), kFragPayloadSize, Message::kPriorityNormal);

        destRxUnicast = dest->Get<Mac::Mac>().GetCounters().mRxUnicast;
        DeliverMeshFragment(*origin, *relay, *extraMsg, macAddrs, originRloc16, destRloc16);
        extraMsg->Free();

        nexus.AdvanceTime(100);
        VerifyOrQuit(dest->Get<Mac::Mac>().GetCounters().mRxUnicast == destRxUnicast + 1);
    }

    // 5. Deliver fragment 2 of `oldestMsg`: since its entry was evicted,
    //    `relay` forwards it to `dest`.

    destRxUnicast = dest->Get<Mac::Mac>().GetCounters().mRxUnicast;
    DeliverMeshFragment(*origin, *relay, *oldestMsg, macAddrs, originRloc16, destRloc16);
    oldestMsg->Free();

    nexus.AdvanceTime(100);
    VerifyOrQuit(dest->Get<Mac::Mac>().GetCounters().mRxUnicast == destRxUnicast + 1);

    // 6. Deliver fragment 2 of `newerMsg`: its `ShouldDrop` entry was retained,
    //    so `relay` still drops it.

    destRxUnicast = dest->Get<Mac::Mac>().GetCounters().mRxUnicast;
    DeliverMeshFragment(*origin, *relay, *newerMsg, macAddrs, originRloc16, destRloc16);
    newerMsg->Free();

    nexus.AdvanceTime(100);
    VerifyOrQuit(dest->Get<Mac::Mac>().GetCounters().mRxUnicast == destRxUnicast);
}

#endif // OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_ENABLE

} // namespace Nexus
} // namespace ot

int main(void)
{
#if OPENTHREAD_CONFIG_DELAY_AWARE_QUEUE_MANAGEMENT_ENABLE
    ot::Nexus::TestEvictNonDroppedBeforeDropped();
    ot::Nexus::TestEvictOldestDroppedWhenAllDropped();
    printf("All tests passed\n");
#else
    printf("Delay-aware queue management is not enabled\n");
#endif
    return 0;
}
