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

#include <limits>
#include <stdio.h>
#include <string.h>
#include <vector>

#include "common/encoding.hpp"
#include "common/serial_number.hpp"
#include "net/ip6_headers.hpp"
#include "net/tcp6.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "platform/nexus_tcp_utils.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormTime          = 13 * 1000;
static constexpr uint32_t kAttachAsChildTime = 5 * 1000;
static constexpr uint32_t kBrActionTime      = 20 * 1000;
static constexpr uint32_t kInfraIfIndex      = 1;

static constexpr uint8_t kCustomTestProto = 253;

static void EnableTrelMdnsIfNeeded(Node &aNode)
{
#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    SuccessOrQuit(aNode.Get<Dns::Multicast::Core>().SetEnabled(true, kInfraIfIndex));
#else
    OT_UNUSED_VARIABLE(aNode);
#endif
}

struct EndpointContext
{
    void Initialize(Node &aNode)
    {
        otTcpEndpointInitializeArgs args;

        ClearAllBytes(mEndpoint);
        ClearAllBytes(mReceiveBuffer);
        ClearAllBytes(mReceivedData);
        mReceivedLength     = 0;
        mEstablished        = false;
        mSendDone           = false;
        mDisconnected       = false;
        mDisconnectedReason = OT_TCP_DISCONNECTED_REASON_NORMAL;

        ClearAllBytes(args);
        args.mContext                  = this;
        args.mEstablishedCallback      = HandleEstablished;
        args.mSendDoneCallback         = HandleSendDone;
        args.mReceiveAvailableCallback = HandleReceiveAvailable;
        args.mDisconnectedCallback     = HandleDisconnected;
        args.mReceiveBuffer            = mReceiveBuffer;
        args.mReceiveBufferSize        = sizeof(mReceiveBuffer);

        SuccessOrQuit(mEndpoint.Initialize(aNode, args));
    }

    static void HandleEstablished(otTcpEndpoint *aEndpoint)
    {
        EndpointContext *context = static_cast<EndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mEstablished = true;
    }

    static void HandleSendDone(otTcpEndpoint *aEndpoint, otLinkedBuffer *aData)
    {
        OT_UNUSED_VARIABLE(aData);

        EndpointContext *context = static_cast<EndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mSendDone = true;
    }

    static void HandleReceiveAvailable(otTcpEndpoint *aEndpoint,
                                       size_t         aBytesAvailable,
                                       bool           aEndOfStream,
                                       size_t         aBytesRemaining)
    {
        OT_UNUSED_VARIABLE(aEndOfStream);
        OT_UNUSED_VARIABLE(aBytesRemaining);

        EndpointContext      *context = static_cast<EndpointContext *>(AsCoreType(aEndpoint).GetContext());
        const otLinkedBuffer *buffer  = nullptr;
        size_t                total   = 0;

        VerifyOrQuit(context != nullptr);

        if (aBytesAvailable > 0)
        {
            SuccessOrQuit(context->mEndpoint.ReceiveByReference(buffer));

            for (; buffer != nullptr; buffer = buffer->mNext)
            {
                VerifyOrQuit(context->mReceivedLength + buffer->mLength <= sizeof(context->mReceivedData));
                memcpy(&context->mReceivedData[context->mReceivedLength], buffer->mData, buffer->mLength);
                context->mReceivedLength += buffer->mLength;
                total += buffer->mLength;
            }

            VerifyOrQuit(total == aBytesAvailable);
            SuccessOrQuit(context->mEndpoint.CommitReceive(total, 0));
        }
    }

    static void HandleDisconnected(otTcpEndpoint *aEndpoint, otTcpDisconnectedReason aReason)
    {
        EndpointContext *context = static_cast<EndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mDisconnected       = true;
        context->mDisconnectedReason = aReason;
    }

    Ip6::Tcp::Endpoint      mEndpoint;
    uint8_t                 mReceiveBuffer[OT_TCP_RECEIVE_BUFFER_SIZE_FEW_HOPS];
    uint8_t                 mReceivedData[2048];
    size_t                  mReceivedLength;
    bool                    mEstablished;
    bool                    mSendDone;
    bool                    mDisconnected;
    otTcpDisconnectedReason mDisconnectedReason;
};

struct ListenerContext
{
    void Initialize(Node &aNode, EndpointContext &aAcceptEndpoint)
    {
        otTcpListenerInitializeArgs args;

        ClearAllBytes(mListener);
        mAcceptEndpoint   = &aAcceptEndpoint;
        mAcceptReadyCount = 0;
        mAcceptDone       = false;

        ClearAllBytes(args);
        args.mContext             = this;
        args.mAcceptReadyCallback = HandleAcceptReady;
        args.mAcceptDoneCallback  = HandleAcceptDone;

        SuccessOrQuit(mListener.Initialize(aNode, args));
    }

    static otTcpIncomingConnectionAction HandleAcceptReady(otTcpListener    *aListener,
                                                           const otSockAddr *aPeer,
                                                           otTcpEndpoint   **aAcceptInto)
    {
        OT_UNUSED_VARIABLE(aPeer);

        ListenerContext *context = static_cast<ListenerContext *>(AsCoreType(aListener).GetContext());

        VerifyOrQuit(context != nullptr);
        VerifyOrQuit(context->mAcceptEndpoint != nullptr);
        context->mAcceptReadyCount++;
        *aAcceptInto = &context->mAcceptEndpoint->mEndpoint;

        return OT_TCP_INCOMING_CONNECTION_ACTION_ACCEPT;
    }

    static void HandleAcceptDone(otTcpListener *aListener, otTcpEndpoint *aEndpoint, const otSockAddr *aPeer)
    {
        OT_UNUSED_VARIABLE(aPeer);

        ListenerContext *context = static_cast<ListenerContext *>(AsCoreType(aListener).GetContext());

        VerifyOrQuit(context != nullptr);
        VerifyOrQuit(aEndpoint == &context->mAcceptEndpoint->mEndpoint);
        context->mAcceptDone = true;
    }

    Ip6::Tcp::Listener mListener;
    EndpointContext   *mAcceptEndpoint;
    uint32_t           mAcceptReadyCount;
    bool               mAcceptDone;
};

//----------------------------------------------------------------------------------------------------------------------
// Test 1: InfraIf Impairment (drop, delay/reorder, duplicate, mutate/corrupt, lifecycle safety)

struct ReceivedTaggedPacket
{
    uint32_t mNodeId;
    uint8_t  mTag;
    uint8_t  mPayloadByte;
    uint64_t mTimestampUs;
};

struct TaggedCaptureContext
{
    Core                             *mCore;
    std::vector<ReceivedTaggedPacket> mPackets;
};

static bool HandleTaggedIp6(Instance &aInstance, Message &aMessage, void *aContext)
{
    TaggedCaptureContext *ctx      = static_cast<TaggedCaptureContext *>(aContext);
    bool                  consumed = false;
    Ip6::Header           header;
    uint8_t               payload[2];

    VerifyOrExit(aMessage.GetOffset() == 0);
    SuccessOrExit(header.ParseFrom(aMessage));
    VerifyOrExit(header.GetNextHeader() == kCustomTestProto);
    VerifyOrExit(aMessage.GetLength() >= sizeof(Ip6::Header) + sizeof(payload));
    SuccessOrExit(aMessage.Read(sizeof(Ip6::Header), payload));

    ctx->mPackets.push_back(
        ReceivedTaggedPacket{aInstance.GetId(), payload[0], payload[1], ctx->mCore->GetNowMicro64()});
    consumed = true;

exit:
    return consumed;
}

static void HandleEchoReplyRecord(void *aContext, const Ip6::Address &aSource, uint16_t aId, uint16_t aSequence)
{
    OT_UNUSED_VARIABLE(aSource);
    OT_UNUSED_VARIABLE(aSequence);

    static_cast<std::vector<uint16_t> *>(aContext)->push_back(aId);
}

static void TestInfraIfImpairment(void)
{
    Core nexus;

    Log("---------------------------------------------------------------------------------------");
    Log("TestInfraIfImpairment");

    VerifyOrQuit(PacketImpairment::AddDelayUs(100, 50) == 150);
    VerifyOrQuit(PacketImpairment::AddDelayUs(std::numeric_limits<uint64_t>::max() - 10, 100) ==
                 std::numeric_limits<uint64_t>::max());

    // 1. Deterministic drop of 2nd of 3 packets
    {
        Node                 &node0 = nexus.CreateNode();
        Node                 &node1 = nexus.CreateNode();
        std::vector<uint16_t> replies;

        struct DropSecondContext
        {
            uint32_t mSrcId;
            uint32_t mDstId;
            uint32_t mCount;
        } dropCtx = {node0.GetId(), node1.GetId(), 0};

        node0.mInfraIf.SetEchoReplyHandler(HandleEchoReplyRecord, &replies);

        nexus.SetInfraIfImpairmentHook(
            [](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aPacket);

                auto *ctx = static_cast<DropSecondContext *>(aContext);

                if ((aInfo.mSrcNodeId == ctx->mSrcId) && (aInfo.mDstNodeId == ctx->mDstId))
                {
                    ctx->mCount++;
                    if (ctx->mCount == 2)
                    {
                        aAction.mDrop = true;
                    }
                }
            },
            &dropCtx);

        node0.mInfraIf.SendEchoRequest(node0.mInfraIf.GetLinkLocalAddress(), node1.mInfraIf.GetLinkLocalAddress(),
                                       0x1001, 4);
        node0.mInfraIf.SendEchoRequest(node0.mInfraIf.GetLinkLocalAddress(), node1.mInfraIf.GetLinkLocalAddress(),
                                       0x1002, 4);
        node0.mInfraIf.SendEchoRequest(node0.mInfraIf.GetLinkLocalAddress(), node1.mInfraIf.GetLinkLocalAddress(),
                                       0x1003, 4);

        nexus.AdvanceTime(100);

        VerifyOrQuit(dropCtx.mCount == 3);
        VerifyOrQuit(replies.size() == 2);
        VerifyOrQuit(replies[0] == 0x1001);
        VerifyOrQuit(replies[1] == 0x1003);

        nexus.SetInfraIfImpairmentHook(nullptr);
        node0.mInfraIf.SetEchoReplyHandler(nullptr, nullptr);
    }

    nexus.Reset();

    // 2. Deterministic delay, exact reordering, duplication, mutation, and checksum corruption
    {
        Node                &node0 = nexus.CreateNode();
        Node                &node1 = nexus.CreateNode();
        TaggedCaptureContext captureCtx{&nexus, {}};
        uint64_t             t0;

        node1.mInfraIf.SetIp6Hook(HandleTaggedIp6, &captureCtx);

        // 2a. Delay packet #1 by 50 ms and let packet #2 pass immediately -> #2 arrives before #1
        {
            uint32_t             txCount = 0;
            uint8_t              p1[2]   = {1, 0xaa};
            uint8_t              p2[2]   = {2, 0xbb};
            std::vector<uint8_t> raw1    = BuildRawIp6Packet(
                node0.mInfraIf.GetLinkLocalAddress(), node1.mInfraIf.GetLinkLocalAddress(), kCustomTestProto, p1, 2);
            std::vector<uint8_t> raw2 = BuildRawIp6Packet(
                node0.mInfraIf.GetLinkLocalAddress(), node1.mInfraIf.GetLinkLocalAddress(), kCustomTestProto, p2, 2);

            nexus.SetInfraIfImpairmentHook(
                [](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction,
                   void *aContext) {
                    OT_UNUSED_VARIABLE(aInfo);
                    OT_UNUSED_VARIABLE(aPacket);

                    auto *count = static_cast<uint32_t *>(aContext);

                    (*count)++;
                    if (*count == 1)
                    {
                        aAction.mDelayUs = 50000;
                    }
                },
                &txCount);

            t0 = nexus.GetNowMicro64();
            SuccessOrQuit(node0.mInfraIf.SendRawIp6(raw1.data(), static_cast<uint16_t>(raw1.size())));
            SuccessOrQuit(node0.mInfraIf.SendRawIp6(raw2.data(), static_cast<uint16_t>(raw2.size())));
            nexus.AdvanceTime(100);

            VerifyOrQuit(captureCtx.mPackets.size() == 2);
            VerifyOrQuit(captureCtx.mPackets[0].mTag == 2);
            VerifyOrQuit(captureCtx.mPackets[0].mTimestampUs == t0);
            VerifyOrQuit(captureCtx.mPackets[1].mTag == 1);
            VerifyOrQuit(captureCtx.mPackets[1].mTimestampUs == t0 + 50000);
        }

        // 2b. Duplication: immediate + delayed dup, delayed + delayed dup, immediate + zero-offset dup, drop + dup
        {
            uint8_t              p[2] = {3, 0x11};
            std::vector<uint8_t> raw  = BuildRawIp6Packet(node0.mInfraIf.GetLinkLocalAddress(),
                                                          node1.mInfraIf.GetLinkLocalAddress(), kCustomTestProto, p, 2);

            captureCtx.mPackets.clear();
            nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                              PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);

                aAction.mDelayUs          = 0;
                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 20000;
            });

            t0 = nexus.GetNowMicro64();
            SuccessOrQuit(node0.mInfraIf.SendRawIp6(raw.data(), static_cast<uint16_t>(raw.size())));
            nexus.AdvanceTime(50);

            VerifyOrQuit(captureCtx.mPackets.size() == 2);
            VerifyOrQuit(captureCtx.mPackets[0].mTimestampUs == t0);
            VerifyOrQuit(captureCtx.mPackets[1].mTimestampUs == t0 + 20000);

            captureCtx.mPackets.clear();
            nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                              PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);

                aAction.mDelayUs          = 30000;
                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 15000;
            });

            t0 = nexus.GetNowMicro64();
            SuccessOrQuit(node0.mInfraIf.SendRawIp6(raw.data(), static_cast<uint16_t>(raw.size())));
            nexus.AdvanceTime(60);

            VerifyOrQuit(captureCtx.mPackets.size() == 2);
            VerifyOrQuit(captureCtx.mPackets[0].mTimestampUs == t0 + 30000);
            VerifyOrQuit(captureCtx.mPackets[1].mTimestampUs == t0 + 45000);

            captureCtx.mPackets.clear();
            nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                              PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);

                aAction.mDelayUs          = 0;
                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 0;
            });

            t0 = nexus.GetNowMicro64();
            SuccessOrQuit(node0.mInfraIf.SendRawIp6(raw.data(), static_cast<uint16_t>(raw.size())));
            nexus.AdvanceTime(10);

            VerifyOrQuit(captureCtx.mPackets.size() == 2);
            VerifyOrQuit(captureCtx.mPackets[0].mTimestampUs == t0);
            VerifyOrQuit(captureCtx.mPackets[1].mTimestampUs == t0);

            captureCtx.mPackets.clear();
            nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                              PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);

                aAction.mDrop             = true;
                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 10000;
            });

            SuccessOrQuit(node0.mInfraIf.SendRawIp6(raw.data(), static_cast<uint16_t>(raw.size())));
            nexus.AdvanceTime(30);
            VerifyOrQuit(captureCtx.mPackets.empty());
        }

        // 2c. In-place mutation, empty resize drop, and ICMPv6 checksum corruption
        {
            uint8_t               p[2] = {4, 0x22};
            std::vector<uint8_t>  raw  = BuildRawIp6Packet(node0.mInfraIf.GetLinkLocalAddress(),
                                                           node1.mInfraIf.GetLinkLocalAddress(), kCustomTestProto, p, 2);
            std::vector<uint16_t> echoReplies;

            captureCtx.mPackets.clear();
            nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                              PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aAction);
                OT_UNUSED_VARIABLE(aContext);

                VerifyOrQuit(aPacket.size() == sizeof(Ip6::Header) + 2);
                aPacket[sizeof(Ip6::Header) + 1] = 0x99;
            });

            SuccessOrQuit(node0.mInfraIf.SendRawIp6(raw.data(), static_cast<uint16_t>(raw.size())));
            nexus.AdvanceTime(10);
            VerifyOrQuit(captureCtx.mPackets.size() == 1);
            VerifyOrQuit(captureCtx.mPackets[0].mTag == 4);
            VerifyOrQuit(captureCtx.mPackets[0].mPayloadByte == 0x99);

            captureCtx.mPackets.clear();
            nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                              PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aAction);
                OT_UNUSED_VARIABLE(aContext);

                aPacket.clear();
            });

            SuccessOrQuit(node0.mInfraIf.SendRawIp6(raw.data(), static_cast<uint16_t>(raw.size())));
            nexus.AdvanceTime(10);
            VerifyOrQuit(captureCtx.mPackets.empty());

            // Corrupting ICMPv6 payload causes checksum rejection (0 echo replies)
            node0.mInfraIf.SetEchoReplyHandler(HandleEchoReplyRecord, &echoReplies);
            nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                              PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aAction);
                OT_UNUSED_VARIABLE(aContext);

                if (aPacket.size() > sizeof(Ip6::Header) + sizeof(Ip6::Icmp6Header))
                {
                    aPacket.back() ^= 0xff;
                }
            });

            node0.mInfraIf.SendEchoRequest(node0.mInfraIf.GetLinkLocalAddress(), node1.mInfraIf.GetLinkLocalAddress(),
                                           0x2001, 8);
            nexus.AdvanceTime(50);
            VerifyOrQuit(echoReplies.empty());

            nexus.SetInfraIfImpairmentHook(nullptr);
            node0.mInfraIf.SendEchoRequest(node0.mInfraIf.GetLinkLocalAddress(), node1.mInfraIf.GetLinkLocalAddress(),
                                           0x2002, 8);
            nexus.AdvanceTime(50);
            VerifyOrQuit(echoReplies.size() == 1);
            VerifyOrQuit(echoReplies[0] == 0x2002);

            node0.mInfraIf.SetEchoReplyHandler(nullptr, nullptr);
        }

        node1.mInfraIf.SetIp6Hook(nullptr);
    }

    nexus.Reset();

    // 3. Lifecycle safety: RemoveNode (receiver and sender), SetNodePowered(false) + reboot, Core::Reset()
    {
        Node                &sender   = nexus.CreateNode();
        Node                &receiver = nexus.CreateNode();
        Node                &observer = nexus.CreateNode();
        TaggedCaptureContext captureCtx{&nexus, {}};
        uint8_t              p[2] = {7, 0x55};
        std::vector<uint8_t> unicastRaw;
        std::vector<uint8_t> mcastRaw;
        uint32_t             senderId   = sender.GetId();
        uint32_t             receiverId = receiver.GetId();
        uint64_t             nextEventUs;

        receiver.mInfraIf.SetIp6Hook(HandleTaggedIp6, &captureCtx);
        observer.mInfraIf.SetIp6Hook(HandleTaggedIp6, &captureCtx);

        unicastRaw = BuildRawIp6Packet(sender.mInfraIf.GetLinkLocalAddress(), receiver.mInfraIf.GetLinkLocalAddress(),
                                       kCustomTestProto, p, 2);
        mcastRaw   = BuildRawIp6Packet(sender.mInfraIf.GetLinkLocalAddress(),
                                       Ip6::Address::GetLinkLocalAllNodesMulticast(), kCustomTestProto, p, 2);

        nexus.SetInfraIfImpairmentHook(
            [](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);

                aAction.mDelayUs          = 50000;
                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 10000;
            });

        // 3a. SetNodePowered(receiver, false) then power back on before delivery -> zero stale deliveries to receiver,
        //     while observer still gets the broadcast packet.
        SuccessOrQuit(sender.mInfraIf.SendRawIp6(unicastRaw.data(), static_cast<uint16_t>(unicastRaw.size())));
        SuccessOrQuit(sender.mInfraIf.SendRawIp6(mcastRaw.data(), static_cast<uint16_t>(mcastRaw.size())));
        nexus.AdvanceTime(10);

        SuccessOrQuit(nexus.SetNodePowered(receiverId, false));
        SuccessOrQuit(nexus.SetNodePowered(receiverId, true));
        receiver.mInfraIf.SetIp6Hook(HandleTaggedIp6, &captureCtx);

        nexus.AdvanceTime(100);
        VerifyOrQuit(captureCtx.mPackets.size() == 2); // primary + duplicate broadcast to observer only
        for (const ReceivedTaggedPacket &pkt : captureCtx.mPackets)
        {
            VerifyOrQuit(pkt.mNodeId == observer.GetId());
        }

        // 3b. RemoveNode(receiver) while unicast delayed+duplicated packets are in flight -> zero stale deliveries
        captureCtx.mPackets.clear();
        SuccessOrQuit(sender.mInfraIf.SendRawIp6(unicastRaw.data(), static_cast<uint16_t>(unicastRaw.size())));
        nexus.AdvanceTime(10);
        SuccessOrQuit(nexus.RemoveNode(receiverId));
        nexus.AdvanceTime(100);
        VerifyOrQuit(captureCtx.mPackets.empty());

        // 3c. RemoveNode(sender) while unicast delayed packet to observer is in flight -> delivers cleanly (no UAF)
        unicastRaw = BuildRawIp6Packet(sender.mInfraIf.GetLinkLocalAddress(), observer.mInfraIf.GetLinkLocalAddress(),
                                       kCustomTestProto, p, 2);
        SuccessOrQuit(sender.mInfraIf.SendRawIp6(unicastRaw.data(), static_cast<uint16_t>(unicastRaw.size())));
        nexus.AdvanceTime(10);
        SuccessOrQuit(nexus.RemoveNode(senderId));
        nexus.AdvanceTime(100);
        VerifyOrQuit(captureCtx.mPackets.size() == 2);
        VerifyOrQuit(captureCtx.mPackets[0].mNodeId == observer.GetId());

        // 3d. Core::Reset() while delayed packets are in flight -> cancels events and clears hooks
        {
            Node &newSender   = nexus.CreateNode();
            Node &newReceiver = nexus.CreateNode();

            captureCtx.mPackets.clear();
            newReceiver.mInfraIf.SetIp6Hook(HandleTaggedIp6, &captureCtx);

            unicastRaw = BuildRawIp6Packet(newSender.mInfraIf.GetLinkLocalAddress(),
                                           newReceiver.mInfraIf.GetLinkLocalAddress(), kCustomTestProto, p, 2);
            SuccessOrQuit(newSender.mInfraIf.SendRawIp6(unicastRaw.data(), static_cast<uint16_t>(unicastRaw.size())));
            nexus.AdvanceTime(10);
            VerifyOrQuit(nexus.GetScheduler().GetNextEventTimeUs(nextEventUs));

            nexus.Reset();
            VerifyOrQuit(!nexus.GetScheduler().GetNextEventTimeUs(nextEventUs));
            nexus.AdvanceTime(100);
            VerifyOrQuit(captureCtx.mPackets.empty());

            // Verify powering off a receiver during immediate primary delivery cancels the delayed duplicate.
            {
                Node    &postA = nexus.CreateNode();
                Node    &postB = nexus.CreateNode();
                uint32_t rxCnt = 0;

                struct PowerOffOnRxCtx
                {
                    Core     *mCore;
                    uint32_t  mNodeId;
                    uint32_t *mRxCnt;
                } powerOffCtx = {&nexus, postB.GetId(), &rxCnt};

                postB.mInfraIf.SetIp6Hook(HandleTaggedIp6, &captureCtx);
                unicastRaw = BuildRawIp6Packet(postA.mInfraIf.GetLinkLocalAddress(),
                                               postB.mInfraIf.GetLinkLocalAddress(), kCustomTestProto, p, 2);
                SuccessOrQuit(postA.mInfraIf.SendRawIp6(unicastRaw.data(), static_cast<uint16_t>(unicastRaw.size())));
                nexus.AdvanceTime(0);
                VerifyOrQuit(captureCtx.mPackets.size() == 1);
                VerifyOrQuit(captureCtx.mPackets[0].mTimestampUs == nexus.GetNowMicro64());

                nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                                  PacketAction &aAction, void *aContext) {
                    OT_UNUSED_VARIABLE(aInfo);
                    OT_UNUSED_VARIABLE(aPacket);
                    OT_UNUSED_VARIABLE(aContext);

                    aAction.mDelayUs          = 0;
                    aAction.mDuplicate        = true;
                    aAction.mDuplicateDelayUs = 20000;
                });

                postB.mInfraIf.SetIp6Hook(
                    [](Instance &aInstance, Message &aMessage, void *aContext) -> bool {
                        OT_UNUSED_VARIABLE(aInstance);
                        OT_UNUSED_VARIABLE(aMessage);

                        auto *ctx = static_cast<PowerOffOnRxCtx *>(aContext);

                        (*ctx->mRxCnt)++;
                        SuccessOrQuit(ctx->mCore->SetNodePowered(ctx->mNodeId, false));
                        return true;
                    },
                    &powerOffCtx);

                SuccessOrQuit(postA.mInfraIf.SendRawIp6(unicastRaw.data(), static_cast<uint16_t>(unicastRaw.size())));
                nexus.AdvanceTime(0);
                VerifyOrQuit(rxCnt == 1);

                SuccessOrQuit(nexus.SetNodePowered(postB.GetId(), true));
                postB.mInfraIf.SetIp6Hook(
                    [](Instance &aInstance, Message &aMessage, void *aContext) -> bool {
                        OT_UNUSED_VARIABLE(aInstance);
                        OT_UNUSED_VARIABLE(aMessage);

                        (*static_cast<uint32_t *>(aContext))++;
                        return true;
                    },
                    &rxCnt);
                nexus.AdvanceTime(50);
                VerifyOrQuit(rxCnt == 1);
            }
        }
    }
}

//----------------------------------------------------------------------------------------------------------------------
// Test 2: InfraIf Ip6Hook + SendRawIp6 + Node::InjectIp6

static void SetupBorderRouterTopology(Core         &aNexus,
                                      Node        *&aBr,
                                      Node        *&aEd,
                                      Node        *&aEth,
                                      Ip6::Address &aBrOmrAddr,
                                      Ip6::Address &aEdOmrAddr,
                                      Ip6::Address &aEthAilAddr)
{
    Ip6::Prefix omrPrefix;
    Ip6::Prefix onLinkPrefix;

    aBr  = &aNexus.CreateNode();
    aEd  = &aNexus.CreateNode();
    aEth = &aNexus.CreateNode();

    aBr->SetName("BR");
    aEd->SetName("ED");
    aEth->SetName("ETH");

    aBr->SetPosition(0.0f, 0.0f, 0.0f);
    aEd->SetPosition(5.0f, 0.0f, 0.0f);

    EnableTrelMdnsIfNeeded(*aBr);
    EnableTrelMdnsIfNeeded(*aEd);

    aNexus.AdvanceTime(0);

    aBr->Form();
    aNexus.AdvanceTime(kFormTime);
    VerifyOrQuit(aBr->Get<Mle::Mle>().IsLeader());

    aBr->Get<BorderRouter::InfraIf>().Init(kInfraIfIndex, true);
    aBr->Get<BorderRouter::RoutingManager>().Init();
    SuccessOrQuit(aBr->Get<BorderRouter::RoutingManager>().SetEnabled(true));

    aEd->Join(*aBr, Node::kAsFed);
    aNexus.AdvanceTime(kAttachAsChildTime + kBrActionTime);
    VerifyOrQuit(aEd->Get<Mle::Mle>().IsAttached());

    SuccessOrQuit(aBr->Get<BorderRouter::RoutingManager>().GetOmrPrefix(omrPrefix));
    SuccessOrQuit(aBr->Get<BorderRouter::RoutingManager>().GetOnLinkPrefix(onLinkPrefix));

    aBrOmrAddr  = aBr->FindMatchingAddress(omrPrefix.ToString().AsCString());
    aEdOmrAddr  = aEd->FindMatchingAddress(omrPrefix.ToString().AsCString());
    aEthAilAddr = aEth->mInfraIf.FindMatchingAddress(onLinkPrefix.ToString().AsCString());
}

static void TestRawIp6TapAndInject(void)
{
    static constexpr uint16_t kServerPort   = 12345;
    static constexpr uint16_t kClientPort   = 40001;
    static constexpr uint16_t kOffMeshPort  = 23456;
    static constexpr uint32_t kClientIsn    = 0x10002000u;
    static constexpr uint32_t kOffMeshIsn   = 0x30004000u;
    static const char         kRawPayload[] = "hello-raw-peer";

    Core         nexus;
    Node        *br;
    Node        *ed;
    Node        *eth;
    Ip6::Address brOmrAddr;
    Ip6::Address edOmrAddr;
    Ip6::Address ethAilAddr;

    Log("---------------------------------------------------------------------------------------");
    Log("TestRawIp6TapAndInject");

    SetupBorderRouterTopology(nexus, br, ed, eth, brOmrAddr, edOmrAddr, ethAilAddr);

    // 1. Validation & error handling for InfraIf::SendRawIp6 and Node::InjectIp6
    {
        uint8_t shortBuf[20];
        uint8_t ipv4Buf[sizeof(Ip6::Header)];
        uint8_t badPayloadLenBuf[sizeof(Ip6::Header) + 4];
        uint8_t truncatedTcpBuf[sizeof(Ip6::Header) + 10];

        ClearAllBytes(shortBuf);
        ClearAllBytes(ipv4Buf);
        ipv4Buf[0] = 0x45;

        VerifyOrQuit(eth->mInfraIf.SendRawIp6(nullptr, sizeof(Ip6::Header)) == kErrorInvalidArgs);
        VerifyOrQuit(eth->mInfraIf.SendRawIp6(shortBuf, 0) == kErrorInvalidArgs);
        VerifyOrQuit(eth->mInfraIf.SendRawIp6(shortBuf, sizeof(shortBuf)) == kErrorInvalidArgs);
        VerifyOrQuit(eth->mInfraIf.SendRawIp6(ipv4Buf, sizeof(ipv4Buf)) == kErrorInvalidArgs);

        VerifyOrQuit(br->InjectIp6(nullptr, sizeof(Ip6::Header)) == kErrorInvalidArgs);
        VerifyOrQuit(br->InjectIp6(shortBuf, 0) == kErrorInvalidArgs);
        VerifyOrQuit(br->InjectIp6(shortBuf, sizeof(shortBuf)) == kErrorInvalidArgs);
        VerifyOrQuit(br->InjectIp6(ipv4Buf, sizeof(ipv4Buf)) == kErrorInvalidArgs);

        {
            std::vector<uint8_t> valid =
                BuildRawIp6Packet(ethAilAddr, brOmrAddr, Ip6::kProtoTcp, shortBuf, sizeof(shortBuf));
            std::vector<uint8_t> truncTcp = BuildRawIp6Packet(ethAilAddr, brOmrAddr, Ip6::kProtoTcp, shortBuf, 10);

            memcpy(badPayloadLenBuf, valid.data(), sizeof(Ip6::Header));
            memset(badPayloadLenBuf + sizeof(Ip6::Header), 0, 4);
            VerifyOrQuit(br->InjectIp6(badPayloadLenBuf, sizeof(badPayloadLenBuf)) == kErrorParse);

            memcpy(truncatedTcpBuf, truncTcp.data(), sizeof(truncatedTcpBuf));
            VerifyOrQuit(br->InjectIp6(truncatedTcpBuf, sizeof(truncatedTcpBuf)) == kErrorParse);
        }

        // Powered-off node rejects both InjectIp6 and SendRawIp6 with kErrorInvalidState
        {
            Node                &offNode = nexus.CreateNode();
            std::vector<uint8_t> valid   = BuildRawIp6Packet(ethAilAddr, brOmrAddr, kCustomTestProto, nullptr, 0);

            SuccessOrQuit(nexus.SetNodePowered(offNode.GetId(), false));
            VerifyOrQuit(offNode.InjectIp6(valid.data(), static_cast<uint16_t>(valid.size())) == kErrorInvalidState);
            VerifyOrQuit(offNode.mInfraIf.SendRawIp6(valid.data(), static_cast<uint16_t>(valid.size())) ==
                         kErrorInvalidState);
            SuccessOrQuit(nexus.RemoveNode(offNode.GetId()));
        }
    }

    // 2. Node::InjectIp6(): bad checksum rejected, valid TCP SYN -> SYN-ACK captured -> final ACK establishes TCP
    {
        EndpointContext serverCtx;
        ListenerContext listenerCtx;
        Ip6::SockAddr   listenAddr;
        ParsedTcpPacket capturedSynAck;
        bool            synAckCaptured = false;

        struct SynAckCapture
        {
            ParsedTcpPacket *mSynAck;
            bool            *mCaptured;
        } synAckCtx = {&capturedSynAck, &synAckCaptured};

        serverCtx.Initialize(*br);
        listenerCtx.Initialize(*br, serverCtx);
        listenAddr.Clear();
        listenAddr.SetPort(kServerPort);
        SuccessOrQuit(listenerCtx.mListener.Listen(listenAddr));

        eth->mInfraIf.SetIp6Hook(
            [](Instance &aInstance, Message &aMessage, void *aContext) -> bool {
                OT_UNUSED_VARIABLE(aInstance);

                auto           *ctx      = static_cast<SynAckCapture *>(aContext);
                bool            consumed = false;
                ParsedTcpPacket parsed;

                if (ParseTcpFromMessage(aMessage, parsed) && (parsed.mSrcPort == kServerPort) &&
                    (parsed.mDstPort == kClientPort) &&
                    ((parsed.mFlags & (kTcpFlagSyn | kTcpFlagAck)) == (kTcpFlagSyn | kTcpFlagAck)))
                {
                    *ctx->mSynAck   = parsed;
                    *ctx->mCaptured = true;
                    consumed        = true;
                }

                return consumed;
            },
            &synAckCtx);

        // Corrupted checksum SYN is rejected cleanly with kErrorDrop
        {
            std::vector<uint8_t> badSyn =
                BuildIp6TcpPacket(ethAilAddr, brOmrAddr, kClientPort, kServerPort, kClientIsn, 0, kTcpFlagSyn, 4096,
                                  nullptr, 0, /* aCorruptChecksum */ true);

            VerifyOrQuit(br->InjectIp6(badSyn.data(), static_cast<uint16_t>(badSyn.size())) == kErrorDrop);
            nexus.AdvanceTime(50);
            VerifyOrQuit(listenerCtx.mAcceptReadyCount == 0);
            VerifyOrQuit(!synAckCaptured);
        }

        // Valid SYN triggers acceptReady and produces a TCP SYN-ACK to eth1
        {
            std::vector<uint8_t> syn = BuildIp6TcpPacket(ethAilAddr, brOmrAddr, kClientPort, kServerPort, kClientIsn, 0,
                                                         kTcpFlagSyn, 4096, nullptr, 0);

            SuccessOrQuit(br->InjectIp6(syn.data(), static_cast<uint16_t>(syn.size())));
            VerifyOrQuit(listenerCtx.mAcceptReadyCount == 1);

            nexus.AdvanceTime(100);
            VerifyOrQuit(synAckCaptured);
            VerifyOrQuit(capturedSynAck.mAck == kClientIsn + 1);
        }

        // Inject final ACK to complete 3-way handshake
        {
            std::vector<uint8_t> ack =
                BuildIp6TcpPacket(ethAilAddr, brOmrAddr, kClientPort, kServerPort, kClientIsn + 1,
                                  capturedSynAck.mSeq + 1, kTcpFlagAck, 4096, nullptr, 0);

            SuccessOrQuit(br->InjectIp6(ack.data(), static_cast<uint16_t>(ack.size())));
            nexus.AdvanceTime(50);
            VerifyOrQuit(listenerCtx.mAcceptDone);
            VerifyOrQuit(serverCtx.mEstablished);
        }

        eth->mInfraIf.SetIp6Hook(nullptr);
        SuccessOrQuit(serverCtx.mEndpoint.Deinitialize());
        SuccessOrQuit(listenerCtx.mListener.Deinitialize());
    }

    // 3. Off-mesh InfraIf peer (SetIp6Hook + SendRawIp6) <-> Border Router <-> Thread node TCP session
    {
        EndpointContext clientCtx;
        Ip6::SockAddr   peerAddr;
        otLinkedBuffer  sendBuffer;

        struct RawPeerState
        {
            Node                *mEth;
            bool                 mSynSeen;
            bool                 mAckSeen;
            bool                 mDataSeen;
            std::vector<uint8_t> mReceivedPayload;
        } peerState = {eth, false, false, false, {}};

        eth->mInfraIf.SetIp6Hook(
            [](Instance &aInstance, Message &aMessage, void *aContext) -> bool {
                OT_UNUSED_VARIABLE(aInstance);

                auto           *state    = static_cast<RawPeerState *>(aContext);
                bool            consumed = false;
                ParsedTcpPacket parsed;

                VerifyOrExit(ParseTcpFromMessage(aMessage, parsed) && (parsed.mDstPort == kOffMeshPort));

                if ((parsed.mFlags & kTcpFlagSyn) != 0)
                {
                    std::vector<uint8_t> synAck = BuildIp6TcpPacket(
                        parsed.mIp6Header.GetDestination(), parsed.mIp6Header.GetSource(), parsed.mDstPort,
                        parsed.mSrcPort, kOffMeshIsn, parsed.mSeq + 1, kTcpFlagSyn | kTcpFlagAck, 4096, nullptr, 0);

                    state->mSynSeen = true;
                    SuccessOrQuit(
                        state->mEth->mInfraIf.SendRawIp6(synAck.data(), static_cast<uint16_t>(synAck.size())));
                    consumed = true;
                }
                else if (((parsed.mFlags & kTcpFlagAck) != 0) && (parsed.mAck == kOffMeshIsn + 1))
                {
                    state->mAckSeen = true;

                    if (!parsed.mPayload.empty())
                    {
                        uint32_t             nextAck = parsed.mSeq + static_cast<uint32_t>(parsed.mPayload.size());
                        std::vector<uint8_t> dataAck = BuildIp6TcpPacket(
                            parsed.mIp6Header.GetDestination(), parsed.mIp6Header.GetSource(), parsed.mDstPort,
                            parsed.mSrcPort, kOffMeshIsn + 1, nextAck, kTcpFlagAck, 4096, nullptr, 0);

                        state->mDataSeen        = true;
                        state->mReceivedPayload = parsed.mPayload;
                        SuccessOrQuit(
                            state->mEth->mInfraIf.SendRawIp6(dataAck.data(), static_cast<uint16_t>(dataAck.size())));
                    }

                    consumed = true;
                }

            exit:
                return consumed;
            },
            &peerState);

        clientCtx.Initialize(*ed);
        peerAddr.Clear();
        peerAddr.SetAddress(ethAilAddr);
        peerAddr.SetPort(kOffMeshPort);

        SuccessOrQuit(clientCtx.mEndpoint.Connect(peerAddr, OT_TCP_CONNECT_NO_FAST_OPEN));
        nexus.AdvanceTime(500);

        VerifyOrQuit(peerState.mSynSeen);
        VerifyOrQuit(peerState.mAckSeen);
        VerifyOrQuit(clientCtx.mEstablished);

        ClearAllBytes(sendBuffer);
        sendBuffer.mData   = reinterpret_cast<const uint8_t *>(kRawPayload);
        sendBuffer.mLength = sizeof(kRawPayload) - 1;
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuffer, 0));

        nexus.AdvanceTime(500);

        VerifyOrQuit(peerState.mDataSeen);
        VerifyOrQuit(peerState.mReceivedPayload.size() == sizeof(kRawPayload) - 1);
        VerifyOrQuit(memcmp(peerState.mReceivedPayload.data(), kRawPayload, sizeof(kRawPayload) - 1) == 0);
        VerifyOrQuit(clientCtx.mSendDone);

        {
            uint32_t             hookHits = 0;
            uint8_t              p[2]     = {1, 2};
            std::vector<uint8_t> raw      = BuildRawIp6Packet(br->mInfraIf.GetLinkLocalAddress(),
                                                              eth->mInfraIf.GetLinkLocalAddress(), kCustomTestProto, p, 2);

            eth->mInfraIf.SetIp6Hook(
                [](Instance &aInstance, Message &aMessage, void *aContext) -> bool {
                    OT_UNUSED_VARIABLE(aInstance);
                    OT_UNUSED_VARIABLE(aMessage);
                    (*static_cast<uint32_t *>(aContext))++;
                    return true;
                },
                &hookHits);
            eth->mInfraIf.Reset();
            SuccessOrQuit(br->mInfraIf.SendRawIp6(raw.data(), static_cast<uint16_t>(raw.size())));
            nexus.AdvanceTime(50);
            VerifyOrQuit(hookHits == 0);
        }

        SuccessOrQuit(clientCtx.mEndpoint.Deinitialize());
    }
}

//----------------------------------------------------------------------------------------------------------------------
// Test 3: End-to-End TCP over InfraIf with deterministic segment drop & out-of-order reordering

static void TestTcpOverInfraIfDropAndReorder(void)
{
    static constexpr uint16_t kEdListenPort = 15555;
    static constexpr uint16_t kEthPort      = 45555;
    static constexpr uint32_t kEthIsn       = 0x55001000u;
    static const char         kSeg1[]       = "FIRST-SEGMENT-";
    static const char         kSeg2[]       = "SECOND-SEGMENT";
    static const char         kRetxData[]   = "retransmit-over-infra";

    Core            nexus;
    Node           *br;
    Node           *ed;
    Node           *eth;
    Ip6::Address    brOmrAddr;
    Ip6::Address    edOmrAddr;
    Ip6::Address    ethAilAddr;
    EndpointContext edServerCtx;
    ListenerContext edListenerCtx;
    Ip6::SockAddr   listenAddr;
    otLinkedBuffer  sendBuffer;

    struct EthTcpPeer
    {
        Node                *mEth;
        bool                 mSynAckSeen;
        uint32_t             mEdIsn;
        uint32_t             mRxDataCount;
        std::vector<uint8_t> mRxData;
    } ethPeer = {nullptr, false, 0, 0, {}};

    Log("---------------------------------------------------------------------------------------");
    Log("TestTcpOverInfraIfDropAndReorder");

    SetupBorderRouterTopology(nexus, br, ed, eth, brOmrAddr, edOmrAddr, ethAilAddr);
    ethPeer.mEth = eth;

    edServerCtx.Initialize(*ed);
    edListenerCtx.Initialize(*ed, edServerCtx);
    listenAddr.Clear();
    listenAddr.SetPort(kEdListenPort);
    SuccessOrQuit(edListenerCtx.mListener.Listen(listenAddr));

    eth->mInfraIf.SetIp6Hook(
        [](Instance &aInstance, Message &aMessage, void *aContext) -> bool {
            OT_UNUSED_VARIABLE(aInstance);

            auto           *peer     = static_cast<EthTcpPeer *>(aContext);
            bool            consumed = false;
            ParsedTcpPacket parsed;

            VerifyOrExit(ParseTcpFromMessage(aMessage, parsed) && (parsed.mSrcPort == kEdListenPort) &&
                         (parsed.mDstPort == kEthPort));

            consumed = true;

            if ((parsed.mFlags & (kTcpFlagSyn | kTcpFlagAck)) == (kTcpFlagSyn | kTcpFlagAck))
            {
                peer->mSynAckSeen = true;
                peer->mEdIsn      = parsed.mSeq;
            }
            else if (!parsed.mPayload.empty())
            {
                uint32_t             ackNum = parsed.mSeq + static_cast<uint32_t>(parsed.mPayload.size());
                uint32_t             seqNum = kEthIsn + 1 + (sizeof(kSeg1) - 1) + (sizeof(kSeg2) - 1);
                std::vector<uint8_t> ackPkt =
                    BuildIp6TcpPacket(parsed.mIp6Header.GetDestination(), parsed.mIp6Header.GetSource(),
                                      parsed.mDstPort, parsed.mSrcPort, seqNum, ackNum, kTcpFlagAck, 4096, nullptr, 0);

                peer->mRxDataCount++;
                peer->mRxData = parsed.mPayload;
                SuccessOrQuit(peer->mEth->mInfraIf.SendRawIp6(ackPkt.data(), static_cast<uint16_t>(ackPkt.size())));
            }

        exit:
            return consumed;
        },
        &ethPeer);

    // Establish TCP connection from eth1 -> ed1
    {
        std::vector<uint8_t> syn = BuildIp6TcpPacket(ethAilAddr, edOmrAddr, kEthPort, kEdListenPort, kEthIsn, 0,
                                                     kTcpFlagSyn, 4096, nullptr, 0);
        std::vector<uint8_t> ack;

        SuccessOrQuit(eth->mInfraIf.SendRawIp6(syn.data(), static_cast<uint16_t>(syn.size())));
        nexus.AdvanceTime(500);
        VerifyOrQuit(ethPeer.mSynAckSeen);

        ack = BuildIp6TcpPacket(ethAilAddr, edOmrAddr, kEthPort, kEdListenPort, kEthIsn + 1, ethPeer.mEdIsn + 1,
                                kTcpFlagAck, 4096, nullptr, 0);

        SuccessOrQuit(eth->mInfraIf.SendRawIp6(ack.data(), static_cast<uint16_t>(ack.size())));
        nexus.AdvanceTime(500);
        VerifyOrQuit(edListenerCtx.mAcceptDone);
        VerifyOrQuit(edServerCtx.mEstablished);
    }

    // 1. Reorder two TCP data segments from eth1 -> ed1 using InfraIfImpairmentHook
    {
        struct ReorderCtx
        {
            uint32_t mEthId;
            uint32_t mSentDataSegs;
        } reorderCtx = {eth->GetId(), 0};

        std::vector<uint8_t> seg1 = BuildIp6TcpPacket(ethAilAddr, edOmrAddr, kEthPort, kEdListenPort, kEthIsn + 1,
                                                      ethPeer.mEdIsn + 1, kTcpFlagAck | kTcpFlagPsh, 4096,
                                                      reinterpret_cast<const uint8_t *>(kSeg1), sizeof(kSeg1) - 1);
        std::vector<uint8_t> seg2 = BuildIp6TcpPacket(
            ethAilAddr, edOmrAddr, kEthPort, kEdListenPort, kEthIsn + 1 + (sizeof(kSeg1) - 1), ethPeer.mEdIsn + 1,
            kTcpFlagAck | kTcpFlagPsh, 4096, reinterpret_cast<const uint8_t *>(kSeg2), sizeof(kSeg2) - 1);

        nexus.SetInfraIfImpairmentHook(
            [](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                auto *ctx = static_cast<ReorderCtx *>(aContext);

                if ((aInfo.mSrcNodeId == ctx->mEthId) &&
                    (aPacket.size() > sizeof(Ip6::Header) + sizeof(Ip6::TcpHeader)) &&
                    (aPacket[Ip6::Header::kNextHeaderFieldOffset] == Ip6::kProtoTcp))
                {
                    ctx->mSentDataSegs++;
                    if (ctx->mSentDataSegs == 1)
                    {
                        aAction.mDelayUs = 60000;
                    }
                }
            },
            &reorderCtx);

        SuccessOrQuit(eth->mInfraIf.SendRawIp6(seg1.data(), static_cast<uint16_t>(seg1.size())));
        SuccessOrQuit(eth->mInfraIf.SendRawIp6(seg2.data(), static_cast<uint16_t>(seg2.size())));

        // After 30 ms, seg2 has arrived out-of-order and is buffered waiting for seg1.
        nexus.AdvanceTime(30);
        VerifyOrQuit(reorderCtx.mSentDataSegs == 2);
        VerifyOrQuit(edServerCtx.mReceivedLength == 0);

        // After 100 ms total, delayed seg1 arrives and TCP delivers both segments in exact order.
        nexus.AdvanceTime(70);
        VerifyOrQuit(edServerCtx.mReceivedLength == (sizeof(kSeg1) - 1) + (sizeof(kSeg2) - 1));
        VerifyOrQuit(memcmp(edServerCtx.mReceivedData, "FIRST-SEGMENT-SECOND-SEGMENT", edServerCtx.mReceivedLength) ==
                     0);
    }

    // 2. Drop first TCP data segment from ed1 -> eth1 and verify TCP RTO retransmission recovers
    {
        struct DropFirstDataCtx
        {
            uint32_t mBrId;
            uint32_t mEthId;
            uint32_t mDataSegsSeen;
        } dropDataCtx = {br->GetId(), eth->GetId(), 0};

        nexus.SetInfraIfImpairmentHook(
            [](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                auto *ctx = static_cast<DropFirstDataCtx *>(aContext);

                if ((aInfo.mSrcNodeId == ctx->mBrId) && (aInfo.mDstNodeId == ctx->mEthId) &&
                    (aPacket.size() > sizeof(Ip6::Header) + sizeof(Ip6::TcpHeader)) &&
                    (aPacket[Ip6::Header::kNextHeaderFieldOffset] == Ip6::kProtoTcp))
                {
                    ctx->mDataSegsSeen++;
                    if (ctx->mDataSegsSeen == 1)
                    {
                        aAction.mDrop = true;
                    }
                }
            },
            &dropDataCtx);

        ClearAllBytes(sendBuffer);
        sendBuffer.mData   = reinterpret_cast<const uint8_t *>(kRetxData);
        sendBuffer.mLength = sizeof(kRetxData) - 1;
        SuccessOrQuit(edServerCtx.mEndpoint.SendByReference(sendBuffer, 0));

        nexus.AdvanceTime(150);
        VerifyOrQuit(dropDataCtx.mDataSegsSeen == 1);
        VerifyOrQuit(ethPeer.mRxDataCount == 0);
        VerifyOrQuit(!edServerCtx.mSendDone);

        nexus.AdvanceTime(5000);
        VerifyOrQuit(dropDataCtx.mDataSegsSeen >= 2);
        VerifyOrQuit(ethPeer.mRxDataCount == 1);
        VerifyOrQuit(ethPeer.mRxData.size() == sizeof(kRetxData) - 1);
        VerifyOrQuit(memcmp(ethPeer.mRxData.data(), kRetxData, sizeof(kRetxData) - 1) == 0);
        VerifyOrQuit(edServerCtx.mSendDone);
    }

    nexus.SetInfraIfImpairmentHook(nullptr);
    eth->mInfraIf.SetIp6Hook(nullptr);
    SuccessOrQuit(edServerCtx.mEndpoint.Deinitialize());
    SuccessOrQuit(edListenerCtx.mListener.Deinitialize());
}

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

//----------------------------------------------------------------------------------------------------------------------
// Test 4: Radio Impairment Hook (Instant & Timed RF Modes)

static bool Is154DataFrame(const std::vector<uint8_t> &aPsdu) { return !aPsdu.empty() && ((aPsdu[0] & 0x07) == 0x01); }

static void TestRadioImpairment(RadioModel::Preset aPreset)
{
    Core nexus;

    Log("---------------------------------------------------------------------------------------");
    Log("TestRadioImpairment (preset=%u)", static_cast<unsigned>(aPreset));

    nexus.GetRadioModel().SetPreset(aPreset);

    {
        Node   &leader = nexus.CreateNode();
        Node   &child  = nexus.CreateNode();
        uint8_t panChannel;

        leader.SetName("LEADER");
        child.SetName("CHILD");
        leader.SetPosition(0.0f, 0.0f, 0.0f);
        child.SetPosition(5.0f, 0.0f, 0.0f);
        AllowLinkBetween(leader, child);

        nexus.AdvanceTime(0);

        leader.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        child.Join(leader, Node::kAsMed);
        nexus.AdvanceTime(kAttachAsChildTime);
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

        panChannel = leader.Get<Mac::Mac>().GetPanChannel();

        // 4a. Drop first 2 data frames from child -> leader (verify retries, 0 ACKs on dropped frames, 3rd succeeds)
        {
            struct DropDataCtx
            {
                uint32_t mChildId;
                uint32_t mLeaderId;
                uint8_t  mChannel;
                uint32_t mDataAttempts;
                uint32_t mAcksDuringDrops;
            } ctx = {child.GetId(), leader.GetId(), panChannel, 0, 0};

            uint32_t retriesBefore = child.Get<Mac::Mac>().GetCounters().mTxRetry;

            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    auto *c = static_cast<DropDataCtx *>(aContext);

                    VerifyOrQuit(aInfo.mChannel == c->mChannel);

                    if (!aInfo.mIsAck && (aInfo.mTxNodeId == c->mChildId) && (aInfo.mRxNodeId == c->mLeaderId) &&
                        Is154DataFrame(aPsdu))
                    {
                        c->mDataAttempts++;
                        if (c->mDataAttempts <= 2)
                        {
                            aAction.mDrop = true;
                        }
                    }
                    else if (aInfo.mIsAck && (aInfo.mTxNodeId == c->mLeaderId) && (aInfo.mRxNodeId == c->mChildId))
                    {
                        if (c->mDataAttempts <= 2)
                        {
                            c->mAcksDuringDrops++;
                        }
                    }
                },
                &ctx);

            nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());
            VerifyOrQuit(ctx.mDataAttempts >= 3);
            VerifyOrQuit(ctx.mAcksDuringDrops == 0);
            VerifyOrQuit(child.Get<Mac::Mac>().GetCounters().mTxRetry >= retriesBefore + 2);
        }

        // 4b. Drop all data frames from child -> leader (verify no ACK generated and ping fails)
        {
            struct DropAllCtx
            {
                uint32_t mChildId;
                uint32_t mLeaderId;
                uint32_t mDropped;
                uint32_t mAckCount;
            } ctx = {child.GetId(), leader.GetId(), 0, 0};

            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    auto *c = static_cast<DropAllCtx *>(aContext);

                    if (!aInfo.mIsAck && (aInfo.mTxNodeId == c->mChildId) && (aInfo.mRxNodeId == c->mLeaderId) &&
                        Is154DataFrame(aPsdu))
                    {
                        c->mDropped++;
                        aAction.mDrop = true;
                    }
                    else if (aInfo.mIsAck && (aInfo.mTxNodeId == c->mLeaderId) && (aInfo.mRxNodeId == c->mChildId))
                    {
                        c->mAckCount++;
                    }
                },
                &ctx);

            nexus.SendAndVerifyNoEchoResponse(child, leader.Get<Mle::Mle>().GetMeshLocalEid(), 0, Ip6::kDefaultHopLimit,
                                              500);
            VerifyOrQuit(ctx.mDropped >= 1);
            VerifyOrQuit(ctx.mAckCount == 0);
        }

        // 4c. Drop first ACK (mIsAck == true) and reject oversized ACK PSDU -> transmitter gets kErrorNoAck and retries
        {
            struct DropAckCtx
            {
                uint32_t mLeaderId;
                uint32_t mChildId;
                uint32_t mAcksSeen;
            } ctx = {leader.GetId(), child.GetId(), 0};

            uint32_t retriesBefore = child.Get<Mac::Mac>().GetCounters().mTxRetry;

            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    auto *c = static_cast<DropAckCtx *>(aContext);

                    if (aInfo.mIsAck && (aInfo.mTxNodeId == c->mLeaderId) && (aInfo.mRxNodeId == c->mChildId))
                    {
                        c->mAcksSeen++;
                        if (c->mAcksSeen == 1)
                        {
                            aAction.mDrop = true;
                        }
                        else if (c->mAcksSeen == 2)
                        {
                            aPsdu.resize(OT_RADIO_FRAME_MAX_SIZE + 1, 0xaa);
                        }
                    }
                },
                &ctx);

            nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());
            VerifyOrQuit(ctx.mAcksSeen >= 3);
            VerifyOrQuit(child.Get<Mac::Mac>().GetCounters().mTxRetry >= retriesBefore + 2);
        }

        // 4d. In-place PSDU mutation (corrupt encrypted payload byte -> mRxErrSec++ and no reply; oversized/empty drop)
        {
            struct MutateCtx
            {
                uint32_t mChildId;
                uint32_t mLeaderId;
                uint32_t mMode;
                uint32_t mTriggered;
            } ctx = {child.GetId(), leader.GetId(), 0, 0};

            uint32_t rxErrSecBefore = leader.Get<Mac::Mac>().GetCounters().mRxErrSec;

            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    OT_UNUSED_VARIABLE(aAction);

                    auto *c = static_cast<MutateCtx *>(aContext);

                    if (!aInfo.mIsAck && (aInfo.mTxNodeId == c->mChildId) && (aInfo.mRxNodeId == c->mLeaderId) &&
                        Is154DataFrame(aPsdu))
                    {
                        c->mTriggered++;
                        if ((c->mMode == 0) && (aPsdu.size() > 6))
                        {
                            aPsdu[aPsdu.size() - 4] ^= 0xff;
                        }
                        else if (c->mMode == 1)
                        {
                            aPsdu.clear();
                        }
                        else if (c->mMode == 2)
                        {
                            aPsdu.resize(OT_RADIO_FRAME_MAX_SIZE + 1, 0xaa);
                        }
                    }
                },
                &ctx);

            nexus.SendAndVerifyNoEchoResponse(child, leader.Get<Mle::Mle>().GetMeshLocalEid(), 0, Ip6::kDefaultHopLimit,
                                              200);
            VerifyOrQuit(ctx.mTriggered >= 1);
            VerifyOrQuit(leader.Get<Mac::Mac>().GetCounters().mRxErrSec > rxErrSecBefore);

            // Empty PSDU resize drops cleanly
            ctx.mMode      = 1;
            ctx.mTriggered = 0;
            nexus.SendAndVerifyNoEchoResponse(child, leader.Get<Mle::Mle>().GetMeshLocalEid(), 0, Ip6::kDefaultHopLimit,
                                              200);
            VerifyOrQuit(ctx.mTriggered >= 1);

            // Oversized PSDU resize (> OT_RADIO_FRAME_MAX_SIZE) drops cleanly without buffer overflow
            ctx.mMode      = 2;
            ctx.mTriggered = 0;
            nexus.SendAndVerifyNoEchoResponse(child, leader.Get<Mle::Mle>().GetMeshLocalEid(), 0, Ip6::kDefaultHopLimit,
                                              200);
            VerifyOrQuit(ctx.mTriggered >= 1);
        }

        // 4e. Deferred radio RX delay and duplication
        {
            struct DelayCtx
            {
                uint32_t mChildId;
                uint32_t mLeaderId;
                bool     mApplied;
            } delayCtx = {child.GetId(), leader.GetId(), false};

            struct EchoTrackCtx
            {
                Core    *mCore;
                uint16_t mId;
                bool     mReceived;
                uint64_t mRxTimeUs;
            } echoTrack = {&nexus, 0x7777, false, 0};

            Ip6::Icmp::Handler icmpHandler(
                [](void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo,
                   const otIcmp6Header *aIcmpHeader) {
                    OT_UNUSED_VARIABLE(aMessage);
                    OT_UNUSED_VARIABLE(aMessageInfo);

                    auto *t = static_cast<EchoTrackCtx *>(aContext);

                    if ((aIcmpHeader->mType == OT_ICMP6_TYPE_ECHO_REPLY) &&
                        (BigEndian::HostSwap16(aIcmpHeader->mData.m16[0]) == t->mId))
                    {
                        t->mReceived = true;
                        t->mRxTimeUs = t->mCore->GetNowMicro64();
                    }
                },
                &echoTrack);

            uint64_t tStart;

            SuccessOrQuit(child.Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    auto *c = static_cast<DelayCtx *>(aContext);

                    if (!aInfo.mIsAck && !c->mApplied && (aInfo.mTxNodeId == c->mChildId) &&
                        (aInfo.mRxNodeId == c->mLeaderId) && Is154DataFrame(aPsdu))
                    {
                        c->mApplied      = true;
                        aAction.mDelayUs = 30000;
                    }
                },
                &delayCtx);

            tStart = nexus.GetNowMicro64();

            child.SendEchoRequest(leader.Get<Mle::Mle>().GetMeshLocalEid(), echoTrack.mId);
            nexus.AdvanceTime(20);
            VerifyOrQuit(delayCtx.mApplied);
            VerifyOrQuit(!echoTrack.mReceived);

            nexus.AdvanceTime(30);
            VerifyOrQuit(echoTrack.mReceived);
            VerifyOrQuit(echoTrack.mRxTimeUs >= tStart + 30000);

            SuccessOrQuit(child.Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));

            // Radio RX duplication: immediate primary + 15 ms delayed duplicate -> mRxTotal += 2, mRxDuplicated++
            {
                struct DupCtx
                {
                    uint32_t mChildId;
                    uint32_t mLeaderId;
                    bool     mApplied;
                } dupCtx = {child.GetId(), leader.GetId(), false};

                uint32_t rxTotalBefore = leader.Get<Mac::Mac>().GetCounters().mRxTotal;
                uint32_t rxDupBefore   = leader.Get<Mac::Mac>().GetCounters().mRxDuplicated;

                nexus.SetRadioImpairmentHook(
                    [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction,
                       void *aContext) {
                        auto *c = static_cast<DupCtx *>(aContext);

                        if (!aInfo.mIsAck && !c->mApplied && (aInfo.mTxNodeId == c->mChildId) &&
                            (aInfo.mRxNodeId == c->mLeaderId) && Is154DataFrame(aPsdu))
                        {
                            c->mApplied               = true;
                            aAction.mDelayUs          = 0;
                            aAction.mDuplicate        = true;
                            aAction.mDuplicateDelayUs = 15000;
                        }
                    },
                    &dupCtx);

                child.SendEchoRequest(leader.Get<Mle::Mle>().GetMeshLocalEid(), 0x7778);
                nexus.AdvanceTime(5);
                VerifyOrQuit(dupCtx.mApplied);
                VerifyOrQuit(leader.Get<Mac::Mac>().GetCounters().mRxTotal >= rxTotalBefore + 1);
                VerifyOrQuit(leader.Get<Mac::Mac>().GetCounters().mRxDuplicated == rxDupBefore);

                nexus.AdvanceTime(25);
                VerifyOrQuit(leader.Get<Mac::Mac>().GetCounters().mRxTotal >= rxTotalBefore + 2);
                VerifyOrQuit(leader.Get<Mac::Mac>().GetCounters().mRxDuplicated >= rxDupBefore + 1);
            }
        }

        // 4f. Radio lifecycle cancellation: SetNodePowered(false) + reboot, RemoveNode, Core::Reset()
        {
            struct LifecycleDelayCtx
            {
                uint32_t mTxId;
                uint32_t mRxId;
                uint32_t mScheduled;
            } lcCtx = {leader.GetId(), child.GetId(), 0};

            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    auto *c = static_cast<LifecycleDelayCtx *>(aContext);

                    if (!aInfo.mIsAck && (aInfo.mTxNodeId == c->mTxId) && (aInfo.mRxNodeId == c->mRxId) &&
                        Is154DataFrame(aPsdu))
                    {
                        c->mScheduled++;
                        aAction.mDelayUs          = 60000;
                        aAction.mDuplicate        = true;
                        aAction.mDuplicateDelayUs = 10000;
                    }
                },
                &lcCtx);

            // Power off child while delayed+duplicated radio frames are in flight, power back on before delivery
            leader.SendEchoRequest(child.Get<Mle::Mle>().GetMeshLocalEid(), 0x8801);
            nexus.AdvanceTime(10);
            VerifyOrQuit(lcCtx.mScheduled >= 1);

            SuccessOrQuit(nexus.SetNodePowered(child.GetId(), false));
            SuccessOrQuit(nexus.SetNodePowered(child.GetId(), true));
            SuccessOrQuit(otPlatRadioReceive(&child.GetInstance(), panChannel));
            VerifyOrQuit(child.Get<Mac::Mac>().GetCounters().mRxTotal == 0);

            nexus.AdvanceTime(100);
            VerifyOrQuit(child.Get<Mac::Mac>().GetCounters().mRxTotal == 0);

            // Re-attach child, then RemoveNode(child) while delayed radio frame is in flight
            child.Get<ThreadNetif>().Up();
            SuccessOrQuit(child.Get<Mle::Mle>().Start());
            nexus.SetRadioImpairmentHook(nullptr);
            nexus.AdvanceTime(kAttachAsChildTime);
            VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

            lcCtx.mScheduled = 0;
            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    auto *c = static_cast<LifecycleDelayCtx *>(aContext);

                    if (!aInfo.mIsAck && (aInfo.mTxNodeId == c->mTxId) && (aInfo.mRxNodeId == c->mRxId) &&
                        Is154DataFrame(aPsdu))
                    {
                        c->mScheduled++;
                        aAction.mDelayUs = 60000;
                    }
                },
                &lcCtx);

            leader.SendEchoRequest(child.Get<Mle::Mle>().GetMeshLocalEid(), 0x8802);
            nexus.AdvanceTime(10);
            VerifyOrQuit(lcCtx.mScheduled >= 1);

            SuccessOrQuit(nexus.RemoveNode(child.GetId()));
            nexus.AdvanceTime(100);

            // Core::Reset() while delayed radio frame is in flight -> cancels cleanly and clears hooks
            {
                Node    &child2 = nexus.CreateNode();
                uint64_t nextEventUs;

                child2.SetPosition(5.0f, 0.0f, 0.0f);
                AllowLinkBetween(leader, child2);
                nexus.SetRadioImpairmentHook(nullptr);
                child2.Join(leader, Node::kAsMed);
                nexus.AdvanceTime(kAttachAsChildTime);
                VerifyOrQuit(child2.Get<Mle::Mle>().IsChild());

                lcCtx.mRxId      = child2.GetId();
                lcCtx.mScheduled = 0;
                nexus.SetRadioImpairmentHook(
                    [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction,
                       void *aContext) {
                        auto *c = static_cast<LifecycleDelayCtx *>(aContext);

                        if (!aInfo.mIsAck && (aInfo.mTxNodeId == c->mTxId) && (aInfo.mRxNodeId == c->mRxId) &&
                            Is154DataFrame(aPsdu))
                        {
                            c->mScheduled++;
                            aAction.mDelayUs = 60000;
                        }
                    },
                    &lcCtx);

                leader.SendEchoRequest(child2.Get<Mle::Mle>().GetMeshLocalEid(), 0x8803);
                nexus.AdvanceTime(10);
                VerifyOrQuit(lcCtx.mScheduled >= 1);

                nexus.Reset();
                VerifyOrQuit(!nexus.GetScheduler().GetNextEventTimeUs(nextEventUs));
                nexus.AdvanceTime(100);
            }
        }
    }
}

//----------------------------------------------------------------------------------------------------------------------
// Test 5: End-to-End Thread TCP Connection under Deterministic Radio Segment Drop

static void TestThreadTcpUnderRadioImpairment(void)
{
    static constexpr uint32_t kAttachToRouterTime = 200 * 1000;
    static constexpr uint16_t kServerPort         = 14321;
    static const char         kPayload[]          = "thread-tcp-recovery-payload";

    Core            nexus;
    Node           &serverNode = nexus.CreateNode();
    Node           &clientNode = nexus.CreateNode();
    EndpointContext serverCtx;
    EndpointContext clientCtx;
    ListenerContext listenerCtx;
    Ip6::SockAddr   listenSockAddr;
    Ip6::SockAddr   serverSockAddr;
    otLinkedBuffer  sendBuffer;

    Log("---------------------------------------------------------------------------------------");
    Log("TestThreadTcpUnderRadioImpairment");

    serverNode.SetName("TCP_SERVER");
    clientNode.SetName("TCP_CLIENT");
    AllowLinkBetween(serverNode, clientNode);

    nexus.AdvanceTime(0);

    serverNode.Form();
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(serverNode.Get<Mle::Mle>().IsLeader());

    clientNode.Join(serverNode);
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(clientNode.Get<Mle::Mle>().IsRouter());

    serverCtx.Initialize(serverNode);
    listenerCtx.Initialize(serverNode, serverCtx);

    listenSockAddr.Clear();
    listenSockAddr.SetPort(kServerPort);
    SuccessOrQuit(listenerCtx.mListener.Listen(listenSockAddr));

    clientCtx.Initialize(clientNode);

    serverSockAddr.Clear();
    serverSockAddr.SetAddress(serverNode.Get<Mle::Mle>().GetMeshLocalEid());
    serverSockAddr.SetPort(kServerPort);
    SuccessOrQuit(clientCtx.mEndpoint.Connect(serverSockAddr, OT_TCP_CONNECT_NO_FAST_OPEN));

    nexus.AdvanceTime(1000);
    VerifyOrQuit(listenerCtx.mAcceptDone);
    VerifyOrQuit(serverCtx.mEstablished);
    VerifyOrQuit(clientCtx.mEstablished);

    // Corrupt a payload byte of the first MAC data frame from client -> server so MAC ACKs it while
    // receiver MAC security drops it, forcing TCP RTO retransmission and recovery.
    {
        struct CorruptFirstTcpCtx
        {
            uint32_t mClientId;
            uint32_t mServerId;
            uint32_t mDataFramesSeen;
        } ctx = {clientNode.GetId(), serverNode.GetId(), 0};

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aAction);

                auto *c = static_cast<CorruptFirstTcpCtx *>(aContext);

                if (!aInfo.mIsAck && (aInfo.mTxNodeId == c->mClientId) && (aInfo.mRxNodeId == c->mServerId) &&
                    Is154DataFrame(aPsdu) && (aPsdu.size() > 6))
                {
                    c->mDataFramesSeen++;
                    if (c->mDataFramesSeen == 1)
                    {
                        aPsdu[aPsdu.size() - 4] ^= 0xff;
                    }
                }
            },
            &ctx);

        ClearAllBytes(sendBuffer);
        sendBuffer.mData   = reinterpret_cast<const uint8_t *>(kPayload);
        sendBuffer.mLength = sizeof(kPayload) - 1;
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuffer, 0));

        // First transmission is corrupted and dropped at receiver; TCP has not delivered it yet.
        nexus.AdvanceTime(150);
        VerifyOrQuit(ctx.mDataFramesSeen == 1);
        VerifyOrQuit(serverCtx.mReceivedLength == 0);
        VerifyOrQuit(!clientCtx.mSendDone);

        // Advance past TCP RTO so client retransmits and completes delivery.
        nexus.AdvanceTime(5000);
        VerifyOrQuit(ctx.mDataFramesSeen >= 2);
        VerifyOrQuit(clientCtx.mSendDone);
        VerifyOrQuit(serverCtx.mReceivedLength == sizeof(kPayload) - 1);
        VerifyOrQuit(memcmp(serverCtx.mReceivedData, kPayload, sizeof(kPayload) - 1) == 0);
    }

    nexus.SetRadioImpairmentHook(nullptr);
    SuccessOrQuit(serverCtx.mEndpoint.Deinitialize());
    SuccessOrQuit(clientCtx.mEndpoint.Deinitialize());
    SuccessOrQuit(listenerCtx.mListener.Deinitialize());
}

static void TestRadioTxReentrantPowerCycle(RadioModel::Preset aPreset)
{
    Core     nexus;
    Node    &leader = nexus.CreateNode();
    Node    &child  = nexus.CreateNode();
    uint8_t  panChannel;
    uint64_t resetBefore;

    Log("---------------------------------------------------------------------------------------");
    Log("TestRadioTxReentrantPowerCycle (preset=%u)", static_cast<unsigned>(aPreset));

    nexus.GetRadioModel().SetPreset(aPreset);

    leader.SetName("LEADER");
    child.SetName("CHILD");
    leader.SetPosition(0.0f, 0.0f, 0.0f);
    child.SetPosition(5.0f, 0.0f, 0.0f);
    AllowLinkBetween(leader, child);

    nexus.AdvanceTime(0);

    leader.Form();
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    child.Join(leader, Node::kAsMed);
    nexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

    panChannel  = leader.Get<Mac::Mac>().GetPanChannel();
    resetBefore = child.GetResetCount();
    SuccessOrQuit(nexus.SetNodePowered(child.GetId(), true));
    VerifyOrQuit(child.GetResetCount() == resetBefore);

    {
        struct PowerCycleTxCtx
        {
            Core    *mCore;
            uint32_t mChildId;
            uint32_t mLeaderId;
            bool     mPowerCycled;
        } ctx = {&nexus, child.GetId(), leader.GetId(), false};

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aAction);

                auto *c = static_cast<PowerCycleTxCtx *>(aContext);

                if (!c->mPowerCycled && !aInfo.mIsAck && (aInfo.mTxNodeId == c->mChildId) &&
                    (aInfo.mRxNodeId == c->mLeaderId) && Is154DataFrame(aPsdu))
                {
                    c->mPowerCycled = true;
                    SuccessOrQuit(c->mCore->SetNodePowered(c->mChildId, false));
                    SuccessOrQuit(c->mCore->SetNodePowered(c->mChildId, true));
                }
            },
            &ctx);

        child.SendEchoRequest(leader.Get<Mle::Mle>().GetMeshLocalEid(), 0x9901);
        nexus.AdvanceTime(100);

        VerifyOrQuit(ctx.mPowerCycled);
        VerifyOrQuit(child.IsPowered());
        VerifyOrQuit(child.GetResetCount() == resetBefore + 2);
        VerifyOrQuit(child.mRadio.mState == Radio::kStateSleep);
        VerifyOrQuit(child.Get<Mac::Mac>().GetCounters().mTxTotal == 0);
        VerifyOrQuit(child.Get<Mle::Mle>().GetRole() == Mle::kRoleDisabled);
    }

    nexus.SetRadioImpairmentHook(nullptr);
    child.Get<ThreadNetif>().Up();
    SuccessOrQuit(child.Get<Mle::Mle>().Start());
    nexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(child.Get<Mle::Mle>().IsChild());
    nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());

    {
        struct PowerCycleAckCtx
        {
            Core    *mCore;
            Node    *mChild;
            uint32_t mChildId;
            uint32_t mLeaderId;
            uint8_t  mChannel;
            bool     mPowerCycled;
        } ctx = {&nexus, &child, child.GetId(), leader.GetId(), panChannel, false};

        resetBefore = child.GetResetCount();

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aPsdu);
                OT_UNUSED_VARIABLE(aAction);

                auto *c = static_cast<PowerCycleAckCtx *>(aContext);

                if (!c->mPowerCycled && aInfo.mIsAck && (aInfo.mTxNodeId == c->mLeaderId) &&
                    (aInfo.mRxNodeId == c->mChildId))
                {
                    c->mPowerCycled = true;
                    SuccessOrQuit(c->mCore->SetNodePowered(c->mChildId, false));
                    SuccessOrQuit(c->mCore->SetNodePowered(c->mChildId, true));
                    SuccessOrQuit(otPlatRadioReceive(&c->mChild->GetInstance(), c->mChannel));
                }
            },
            &ctx);

        child.SendEchoRequest(leader.Get<Mle::Mle>().GetMeshLocalEid(), 0x9902);
        nexus.AdvanceTime(100);

        VerifyOrQuit(ctx.mPowerCycled);
        VerifyOrQuit(child.IsPowered());
        VerifyOrQuit(child.GetResetCount() == resetBefore + 2);
        VerifyOrQuit(child.mRadio.mState == Radio::kStateReceive);
        VerifyOrQuit(child.Get<Mac::Mac>().GetCounters().mTxTotal == 0);
    }

    nexus.SetRadioImpairmentHook(nullptr);
    child.Get<ThreadNetif>().Up();
    SuccessOrQuit(child.Get<Mle::Mle>().Start());
    nexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(child.Get<Mle::Mle>().IsChild());
    nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());

    {
        struct DisableEnableAckCtx
        {
            Node    *mChild;
            uint32_t mChildId;
            uint32_t mLeaderId;
            bool     mToggled;
        } ctx = {&child, child.GetId(), leader.GetId(), false};

        uint32_t txTotalBefore      = child.Get<Mac::Mac>().GetCounters().mTxTotal;
        uint64_t disableCountBefore = child.mRadio.mDisableCount;

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aPsdu);
                OT_UNUSED_VARIABLE(aAction);

                auto *c = static_cast<DisableEnableAckCtx *>(aContext);

                if (!c->mToggled && aInfo.mIsAck && (aInfo.mTxNodeId == c->mLeaderId) &&
                    (aInfo.mRxNodeId == c->mChildId))
                {
                    c->mToggled = true;
                    SuccessOrQuit(otPlatRadioDisable(&c->mChild->GetInstance()));
                    SuccessOrQuit(otPlatRadioEnable(&c->mChild->GetInstance()));
                }
            },
            &ctx);

        child.SendEchoRequest(leader.Get<Mle::Mle>().GetMeshLocalEid(), 0x9903);

        for (uint32_t ms = 0; !ctx.mToggled && (ms < 50); ms++)
        {
            nexus.AdvanceTime(1);
        }

        VerifyOrQuit(ctx.mToggled);
        VerifyOrQuit(child.mRadio.mDisableCount == disableCountBefore + 1);
        VerifyOrQuit(child.mRadio.mState == Radio::kStateSleep);
        VerifyOrQuit(child.Get<Mac::Mac>().GetCounters().mTxTotal == txTotalBefore);
    }

    nexus.SetRadioImpairmentHook(nullptr);
}

static void TestScheduledTxReentrantDisableEnable(RadioModel::Preset aPreset)
{
    static constexpr uint8_t           kChannel     = 15;
    static constexpr Mac::PanId        kPanId       = 0xabcd;
    static constexpr Mac::ShortAddress kTxShortAddr = 0x1000;
    static constexpr Mac::ShortAddress kRxShortAddr = 0x2000;

    Core                    nexus;
    Node                   &txNode  = nexus.CreateNode();
    Node                   &rxNode  = nexus.CreateNode();
    Mac::TxFrame           &txFrame = txNode.Get<ot::Radio::Radio>().GetScheduledTxFrame();
    Mac::TxFrame::BuildInfo buildInfo;
    uint64_t                disableCountBefore;
    uint64_t                txTime;
    const NodeKpi          *txKpi;

    Log("---------------------------------------------------------------------------------------");
    Log("TestScheduledTxReentrantDisableEnable (preset=%u)", static_cast<unsigned>(aPreset));

    nexus.GetRadioModel().SetPreset(aPreset);

    txNode.SetName("TX");
    rxNode.SetName("RX");
    txNode.SetPosition(0.0f, 0.0f, 0.0f);
    rxNode.SetPosition(5.0f, 0.0f, 0.0f);
    AllowLinkBetween(txNode, rxNode);

    nexus.AdvanceTime(0);

    txNode.Get<ot::Radio::Radio>().SetPanId(kPanId);
    txNode.Get<ot::Radio::Radio>().SetShortAddress(kTxShortAddr);
    SuccessOrQuit(txNode.Get<ot::Radio::Radio>().Receive(kChannel));

    rxNode.Get<ot::Radio::Radio>().SetPanId(kPanId);
    rxNode.Get<ot::Radio::Radio>().SetShortAddress(kRxShortAddr);
    SuccessOrQuit(rxNode.Get<ot::Radio::Radio>().Receive(kChannel));

    buildInfo.mType    = Mac::Frame::kTypeData;
    buildInfo.mVersion = Mac::Frame::kVersion2006;
    buildInfo.mAddrs.mSource.SetShort(kTxShortAddr);
    buildInfo.mAddrs.mDestination.SetShort(kRxShortAddr);
    buildInfo.mPanIds.SetBothSourceDestination(kPanId);
    txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    txFrame.SetChannel(kChannel);
    txFrame.SetIsHeaderUpdated(true);
    txFrame.SetIsSecurityProcessed(true);
    txFrame.SetCsmaCaEnabled(false);

    disableCountBefore = txNode.mRadio.mDisableCount;

    {
        struct ScheduledDisableEnableAckCtx
        {
            Node    *mTxNode;
            uint32_t mTxNodeId;
            uint32_t mRxNodeId;
            bool     mToggled;
        } ctx = {&txNode, txNode.GetId(), rxNode.GetId(), false};

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aPsdu);
                OT_UNUSED_VARIABLE(aAction);

                auto *c = static_cast<ScheduledDisableEnableAckCtx *>(aContext);

                if (!c->mToggled && aInfo.mIsAck && (aInfo.mTxNodeId == c->mRxNodeId) &&
                    (aInfo.mRxNodeId == c->mTxNodeId))
                {
                    c->mToggled = true;
                    SuccessOrQuit(otPlatRadioDisable(&c->mTxNode->GetInstance()));
                    SuccessOrQuit(otPlatRadioEnable(&c->mTxNode->GetInstance()));
                }
            },
            &ctx);

        txTime = txNode.Get<ot::Radio::Radio>().GetNow() + 500;
        SuccessOrQuit(txNode.Get<ot::Radio::Radio>().ScheduleTx(txTime));

        for (uint32_t ms = 0; !ctx.mToggled && (ms < 50); ms++)
        {
            nexus.AdvanceTime(1);
        }

        VerifyOrQuit(ctx.mToggled);
        VerifyOrQuit(txNode.mRadio.mDisableCount == disableCountBefore + 1);
        VerifyOrQuit(txNode.mRadio.mState == Radio::kStateSleep);

        txKpi = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId());
        VerifyOrQuit(txKpi != nullptr);
        VerifyOrQuit(txKpi->mTxAcked == 0);
        VerifyOrQuit(txKpi->mTxNoAck == 0);
        VerifyOrQuit(txKpi->mRxOk == 0);
    }

    nexus.SetRadioImpairmentHook(nullptr);

    txTime = txNode.Get<ot::Radio::Radio>().GetNow() + 500;
    SuccessOrQuit(txNode.Get<ot::Radio::Radio>().ScheduleTx(txTime));
    nexus.AdvanceTime(10);

    txKpi = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId());
    VerifyOrQuit(txKpi != nullptr);
    VerifyOrQuit(txKpi->mTxAcked == 1);
    VerifyOrQuit(txKpi->mTxNoAck == 0);
    VerifyOrQuit(txKpi->mRxOk == 1);
}

#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

//----------------------------------------------------------------------------------------------------------------------
// Test 6: Shared IPv6+TCP Wire-Packet Utilities (`nexus_tcp_utils`)

static void TestTcpWirePacketUtils(void)
{
    static const char kPayload[] = "wire-tcp-helper-payload";

    Ip6::Address    srcAddr;
    Ip6::Address    dstAddr;
    TcpPacketParams params;
    ParsedTcpPacket parsed;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTcpWirePacketUtils");

    SuccessOrQuit(srcAddr.FromString("fd00::1"));
    SuccessOrQuit(dstAddr.FromString("fd00::2"));

    // 1. IPv6 Traffic Class (DSCP + all 4 ECN values) and in-place mutation helpers
    {
        static const Ip6::Ecn kEcnValues[] = {
            Ip6::kEcnNotCapable,
            Ip6::kEcnCapable0,
            Ip6::kEcnCapable1,
            Ip6::kEcnMarked,
        };

        for (Ip6::Ecn ecn : kEcnValues)
        {
            uint8_t              tc   = 0;
            uint8_t              dscp = 0;
            Ip6::Ecn             gotEcn;
            std::vector<uint8_t> pkt;

            params              = TcpPacketParams{};
            params.mSource      = srcAddr;
            params.mDestination = dstAddr;
            params.mHopLimit    = 42;
            params.mDscp        = 0x2e;
            params.mEcn         = ecn;
            params.mSrcPort     = 12345;
            params.mDstPort     = 54321;
            params.mSeq         = 0x11223344u;
            params.mAck         = 0x55667788u;
            params.mFlags       = kTcpFlagAck | kTcpFlagEce | kTcpFlagCwr;
            params.mWindow      = 8192;
            params.mPayload     = reinterpret_cast<const uint8_t *>(kPayload);
            params.mPayloadLen  = sizeof(kPayload) - 1;

            pkt = BuildIp6TcpPacket(params);
            VerifyOrQuit(ParseTcpPacket(pkt, parsed));
            VerifyOrQuit(parsed.mChecksumValid);
            VerifyOrQuit(parsed.mOptionsValid);
            VerifyOrQuit(parsed.mIp6Header.GetHopLimit() == 42);
            VerifyOrQuit(parsed.mDscp == 0x2e);
            VerifyOrQuit(parsed.mEcn == ecn);
            VerifyOrQuit(parsed.mTrafficClass == static_cast<uint8_t>((0x2eu << 2) | static_cast<uint8_t>(ecn)));
            VerifyOrQuit(parsed.mSrcPort == 12345);
            VerifyOrQuit(parsed.mDstPort == 54321);
            VerifyOrQuit(parsed.mSeq == 0x11223344u);
            VerifyOrQuit(parsed.mAck == 0x55667788u);
            VerifyOrQuit(parsed.mFlags == (kTcpFlagAck | kTcpFlagEce | kTcpFlagCwr));
            VerifyOrQuit(parsed.mWindow == 8192);
            VerifyOrQuit(parsed.mPayload.size() == sizeof(kPayload) - 1);
            VerifyOrQuit(memcmp(parsed.mPayload.data(), kPayload, sizeof(kPayload) - 1) == 0);

            VerifyOrQuit(GetIp6TrafficClass(pkt, tc));
            VerifyOrQuit(tc == parsed.mTrafficClass);
            VerifyOrQuit(GetIp6Dscp(pkt, dscp));
            VerifyOrQuit(dscp == 0x2e);
            VerifyOrQuit(GetIp6Ecn(pkt, gotEcn));
            VerifyOrQuit(gotEcn == ecn);

            VerifyOrQuit(SetIp6Ecn(pkt, Ip6::kEcnMarked));
            VerifyOrQuit(GetIp6Dscp(pkt, dscp));
            VerifyOrQuit(GetIp6Ecn(pkt, gotEcn));
            VerifyOrQuit(dscp == 0x2e);
            VerifyOrQuit(gotEcn == Ip6::kEcnMarked);
            VerifyOrQuit(VerifyIp6TcpChecksum(pkt));

            VerifyOrQuit(SetIp6Dscp(pkt, 0x12));
            VerifyOrQuit(GetIp6Dscp(pkt, dscp));
            VerifyOrQuit(GetIp6Ecn(pkt, gotEcn));
            VerifyOrQuit(dscp == 0x12);
            VerifyOrQuit(gotEcn == Ip6::kEcnMarked);
            VerifyOrQuit(VerifyIp6TcpChecksum(pkt));

            VerifyOrQuit(SetIp6TrafficClass(pkt, 0xa5));
            VerifyOrQuit(GetIp6TrafficClass(pkt, tc));
            VerifyOrQuit(tc == 0xa5);
            VerifyOrQuit(VerifyIp6TcpChecksum(pkt));
        }
    }

    // 2. TCP options: SYN with MSS, WScale, SACK-Permitted, Timestamps, TFO empty request, NOP, EOL
    {
        std::vector<uint8_t> pkt;

        params                            = TcpPacketParams{};
        params.mSource                    = srcAddr;
        params.mDestination               = dstAddr;
        params.mSrcPort                   = 40000;
        params.mDstPort                   = 443;
        params.mSeq                       = 0x01020304u;
        params.mFlags                     = kTcpFlagSyn | kTcpFlagEce | kTcpFlagCwr;
        params.mWindow                    = 4096;
        params.mUrgentPointer             = 0x0007;
        params.mOptions.mNopCount         = 2;
        params.mOptions.mHasMss           = true;
        params.mOptions.mMss              = 1220;
        params.mOptions.mHasWScale        = true;
        params.mOptions.mWScale           = 5;
        params.mOptions.mHasSackPermitted = true;
        params.mOptions.mHasTimestamp     = true;
        params.mOptions.mTsVal            = 0x10203040u;
        params.mOptions.mTsEcr            = 0x50607080u;
        params.mOptions.mHasFastOpen      = true;
        params.mOptions.mHasEol           = true;

        pkt = BuildIp6TcpPacket(params);
        VerifyOrQuit(ParseTcpPacket(pkt, parsed));
        VerifyOrQuit(parsed.mChecksumValid);
        VerifyOrQuit(parsed.mOptionsValid);
        VerifyOrQuit(parsed.mUrgentPointer == 0x0007);
        VerifyOrQuit(parsed.mOptions.mNopCount == 2);
        VerifyOrQuit(parsed.mOptions.mHasMss && (parsed.mOptions.mMss == 1220));
        VerifyOrQuit(parsed.mOptions.mHasWScale && (parsed.mOptions.mWScale == 5));
        VerifyOrQuit(parsed.mOptions.mHasSackPermitted);
        VerifyOrQuit(parsed.mOptions.mHasTimestamp);
        VerifyOrQuit(parsed.mOptions.mTsVal == 0x10203040u);
        VerifyOrQuit(parsed.mOptions.mTsEcr == 0x50607080u);
        VerifyOrQuit(parsed.mOptions.mHasFastOpen && parsed.mOptions.mFastOpenCookie.empty());
        VerifyOrQuit(parsed.mOptions.mHasEol);
        VerifyOrQuit((parsed.mHeaderLen % 4) == 0);
        VerifyOrQuit(parsed.mRawOptions.size() == static_cast<size_t>(parsed.mHeaderLen - sizeof(Ip6::TcpHeader)));
    }

    // 3. TFO with 8-byte cookie + SACK blocks + unknown option skip before known option
    {
        static const uint8_t kUnknownThenMss[] = {253, 4, 0x12, 0x34, kTcpOptionMss, 4, 0x04, 0xc4};

        std::vector<uint8_t> pkt;
        TcpOptions           parsedOpts;

        params                          = TcpPacketParams{};
        params.mSource                  = srcAddr;
        params.mDestination             = dstAddr;
        params.mSrcPort                 = 40001;
        params.mDstPort                 = 80;
        params.mSeq                     = 1000;
        params.mAck                     = 2000;
        params.mFlags                   = kTcpFlagAck;
        params.mWindow                  = 6000;
        params.mOptions.mSackBlocks     = {{2100, 2200}, {2400, 2600}};
        params.mOptions.mHasFastOpen    = true;
        params.mOptions.mFastOpenCookie = {0xde, 0xad, 0xbe, 0xef, 0xca, 0xfe, 0xba, 0xbe};
        params.mExtraRawOptions.assign(kUnknownThenMss, kUnknownThenMss + sizeof(kUnknownThenMss));

        pkt = BuildIp6TcpPacket(params);
        VerifyOrQuit(ParseTcpPacket(pkt, parsed));
        VerifyOrQuit(parsed.mChecksumValid);
        VerifyOrQuit(parsed.mOptionsValid);
        VerifyOrQuit(parsed.mOptions.mSackBlocks.size() == 2);
        VerifyOrQuit((parsed.mOptions.mSackBlocks[0].mLeftEdge == 2100) &&
                     (parsed.mOptions.mSackBlocks[0].mRightEdge == 2200));
        VerifyOrQuit((parsed.mOptions.mSackBlocks[1].mLeftEdge == 2400) &&
                     (parsed.mOptions.mSackBlocks[1].mRightEdge == 2600));
        VerifyOrQuit(parsed.mOptions.mHasFastOpen);
        VerifyOrQuit(parsed.mOptions.mFastOpenCookie == params.mOptions.mFastOpenCookie);
        VerifyOrQuit(parsed.mOptions.mHasMss && (parsed.mOptions.mMss == 1220));

        VerifyOrQuit(ParseTcpOptions(kUnknownThenMss, sizeof(kUnknownThenMss), parsedOpts));
        VerifyOrQuit(parsedOpts.mHasMss && (parsedOpts.mMss == 1220));
    }

    // 4. Checksum corruption, RecomputeIp6TcpChecksum() after resize, and malformed packet rejection
    {
        std::vector<uint8_t> pkt = BuildIp6TcpPacket(srcAddr, dstAddr, 1111, 2222, 10, 20, kTcpFlagAck | kTcpFlagPsh,
                                                     4096, reinterpret_cast<const uint8_t *>(kPayload),
                                                     sizeof(kPayload) - 1, /* aCorruptChecksum */ true);
        std::vector<uint8_t> badPkt;

        VerifyOrQuit(ParseTcpPacket(pkt, parsed));
        VerifyOrQuit(!parsed.mChecksumValid);
        VerifyOrQuit(!VerifyIp6TcpChecksum(pkt));

        pkt[sizeof(Ip6::Header) + 13] |= kTcpFlagFin;
        pkt.push_back('!');
        VerifyOrQuit(RecomputeIp6TcpChecksum(pkt));
        VerifyOrQuit(VerifyIp6TcpChecksum(pkt));
        VerifyOrQuit(ParseTcpPacket(pkt, parsed));
        VerifyOrQuit(parsed.mChecksumValid);
        VerifyOrQuit((parsed.mFlags & kTcpFlagFin) != 0);
        VerifyOrQuit(parsed.mPayload.size() == sizeof(kPayload));
        VerifyOrQuit(parsed.mPayload.back() == '!');

        VerifyOrQuit(RecomputeIp6TcpChecksum(pkt, /* aCorruptChecksum */ true));
        VerifyOrQuit(!VerifyIp6TcpChecksum(pkt));

        // Malformed headers rejected cleanly with parsed output cleared
        badPkt = std::vector<uint8_t>(10, 0);
        VerifyOrQuit(!ParseTcpPacket(badPkt, parsed));
        VerifyOrQuit(parsed.mSrcPort == 0);
        VerifyOrQuit(!VerifyIp6TcpChecksum(badPkt));
        VerifyOrQuit(!RecomputeIp6TcpChecksum(badPkt));

        badPkt    = pkt;
        badPkt[0] = 0x45;
        VerifyOrQuit(!ParseTcpPacket(badPkt, parsed));
        VerifyOrQuit(!VerifyIp6TcpChecksum(badPkt));
        VerifyOrQuit(!RecomputeIp6TcpChecksum(badPkt));

        badPkt                                      = pkt;
        badPkt[Ip6::Header::kNextHeaderFieldOffset] = Ip6::kProtoUdp;
        VerifyOrQuit(!ParseTcpPacket(badPkt, parsed));
        VerifyOrQuit(!VerifyIp6TcpChecksum(badPkt));
        VerifyOrQuit(!RecomputeIp6TcpChecksum(badPkt));

        badPkt = pkt;
        BigEndian::WriteUint16(1, &badPkt[Ip6::Header::kPayloadLengthFieldOffset]);
        VerifyOrQuit(!ParseTcpPacket(badPkt, parsed));
        VerifyOrQuit(!VerifyIp6TcpChecksum(badPkt));

        badPkt                           = pkt;
        badPkt[sizeof(Ip6::Header) + 12] = 0x40;
        VerifyOrQuit(!ParseTcpPacket(badPkt, parsed));
        VerifyOrQuit(parsed.mSrcPort == 0);
        VerifyOrQuit(!RecomputeIp6TcpChecksum(badPkt));

        badPkt                           = pkt;
        badPkt[sizeof(Ip6::Header) + 12] = 0xf0;
        VerifyOrQuit(!ParseTcpPacket(badPkt, parsed));
        VerifyOrQuit(!RecomputeIp6TcpChecksum(badPkt));
    }

    // 5. Option encoder overflow & malformed option parser rejection
    {
        static const uint8_t kTruncOpt[]         = {kTcpOptionMss};
        static const uint8_t kZeroLenOpt[]       = {kTcpOptionMss, 0, 0, 0};
        static const uint8_t kOneLenOpt[]        = {kTcpOptionMss, 1, 0, 0};
        static const uint8_t kOverrunOpt[]       = {kTcpOptionMss, 4, 0x05};
        static const uint8_t kBadMssLen[]        = {kTcpOptionMss, 3, 0x05};
        static const uint8_t kBadWsLen[]         = {kTcpOptionWScale, 4, 1, 0};
        static const uint8_t kBadSackPerm[]      = {kTcpOptionSackPermitted, 3, 0};
        static const uint8_t kEmptySack[]        = {kTcpOptionSack, 2};
        static const uint8_t kBadSackLen[]       = {kTcpOptionSack, 6, 0, 0, 0, 1};
        static const uint8_t kBadTsLen[]         = {kTcpOptionTimestamp, 6, 0, 0, 0, 1};
        static const uint8_t kEolThenMalformed[] = {kTcpOptionEol, kTcpOptionMss};

        TcpOptions           opts;
        std::vector<uint8_t> encoded;
        std::vector<uint8_t> badOptPkt;

        opts.mSackBlocks = {{1, 2}, {3, 4}, {5, 6}, {7, 8}, {9, 10}};
        VerifyOrQuit(!EncodeTcpOptions(opts, encoded));
        VerifyOrQuit(encoded.empty());

        opts                 = TcpOptions{};
        opts.mHasFastOpen    = true;
        opts.mFastOpenCookie = std::vector<uint8_t>(kMaxTcpOptionsSize, 0xaa);
        VerifyOrQuit(!EncodeTcpOptions(opts, encoded));

        opts               = TcpOptions{};
        opts.mSackBlocks   = {{1, 2}, {3, 4}, {5, 6}, {7, 8}};
        opts.mHasTimestamp = true;
        VerifyOrQuit(!EncodeTcpOptions(opts, encoded));
        VerifyOrQuit(encoded.empty());

        VerifyOrQuit(!ParseTcpOptions(kTruncOpt, sizeof(kTruncOpt), opts));
        VerifyOrQuit(!ParseTcpOptions(kZeroLenOpt, sizeof(kZeroLenOpt), opts));
        VerifyOrQuit(!ParseTcpOptions(kOneLenOpt, sizeof(kOneLenOpt), opts));
        VerifyOrQuit(!ParseTcpOptions(kOverrunOpt, sizeof(kOverrunOpt), opts));
        VerifyOrQuit(!ParseTcpOptions(kBadMssLen, sizeof(kBadMssLen), opts));
        VerifyOrQuit(!ParseTcpOptions(kBadWsLen, sizeof(kBadWsLen), opts));
        VerifyOrQuit(!ParseTcpOptions(kBadSackPerm, sizeof(kBadSackPerm), opts));
        VerifyOrQuit(!ParseTcpOptions(kEmptySack, sizeof(kEmptySack), opts));
        VerifyOrQuit(!ParseTcpOptions(kBadSackLen, sizeof(kBadSackLen), opts));
        VerifyOrQuit(!ParseTcpOptions(kBadTsLen, sizeof(kBadTsLen), opts));
        VerifyOrQuit(!opts.mHasMss);

        VerifyOrQuit(ParseTcpOptions(kEolThenMalformed, sizeof(kEolThenMalformed), opts));
        VerifyOrQuit(opts.mHasEol && !opts.mHasMss);

        params                  = TcpPacketParams{};
        params.mSource          = srcAddr;
        params.mDestination     = dstAddr;
        params.mSrcPort         = 1234;
        params.mDstPort         = 5678;
        params.mFlags           = kTcpFlagSyn;
        params.mExtraRawOptions = {kTcpOptionMss, 3, 0x05, kTcpOptionNop};
        badOptPkt               = BuildIp6TcpPacket(params);
        VerifyOrQuit(ParseTcpPacket(badOptPkt, parsed));
        VerifyOrQuit(parsed.mChecksumValid);
        VerifyOrQuit(!parsed.mOptionsValid);
    }
}

//----------------------------------------------------------------------------------------------------------------------
// Test 7: Thread-Netif IPv6 Impairment Hook (selective TCP drop, reorder/delay, duplicate, ECN CE, lifecycle)

static void SetupTwoNodeThreadMesh(Core &aNexus, Node *&aLeader, Node *&aClient)
{
    aLeader = &aNexus.CreateNode();
    aClient = &aNexus.CreateNode();

    aLeader->SetName("LEADER");
    aClient->SetName("CLIENT");
    aLeader->SetPosition(0.0f, 0.0f, 0.0f);
    aClient->SetPosition(5.0f, 0.0f, 0.0f);
    EnableTrelMdnsIfNeeded(*aLeader);
    EnableTrelMdnsIfNeeded(*aClient);
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    AllowLinkBetween(*aLeader, *aClient);
#endif

    aNexus.AdvanceTime(0);

    aLeader->Form();
    aNexus.AdvanceTime(kFormTime);
    VerifyOrQuit(aLeader->Get<Mle::Mle>().IsLeader());

    aClient->Join(*aLeader, Node::kAsMed);
    aNexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(aClient->Get<Mle::Mle>().IsChild());
}

static bool IsIcmpEchoRequestPacket(const std::vector<uint8_t> &aPacket, uint16_t aExpectedId)
{
    bool             match = false;
    Ip6::Header      header;
    Ip6::Icmp6Header icmp;

    VerifyOrExit(aPacket.size() >= sizeof(Ip6::Header) + sizeof(Ip6::Icmp6Header));
    memcpy(&header, aPacket.data(), sizeof(header));
    VerifyOrExit(header.IsVersion6() && (header.GetNextHeader() == Ip6::kProtoIcmp6));
    memcpy(&icmp, aPacket.data() + sizeof(Ip6::Header), sizeof(icmp));
    VerifyOrExit((icmp.GetType() == Ip6::Icmp6Header::kTypeEchoRequest) && (icmp.GetId() == aExpectedId));
    match = true;

exit:
    return match;
}

static void TestThreadIp6Impairment(void)
{
    static constexpr uint16_t kServerPort  = 16200;
    static constexpr size_t   kMssPayload  = 462;
    static constexpr size_t   kTwoSegBytes = kMssPayload * 2;

    Core            nexus;
    Node           *serverNode;
    Node           *clientNode;
    EndpointContext serverCtx;
    EndpointContext clientCtx;
    ListenerContext listenerCtx;
    Ip6::SockAddr   listenSockAddr;
    Ip6::SockAddr   serverSockAddr;
    otLinkedBuffer  sendBuffer;
    uint8_t         txBuf[kTwoSegBytes];

    Log("---------------------------------------------------------------------------------------");
    Log("TestThreadIp6Impairment");

    for (size_t i = 0; i < sizeof(txBuf); i++)
    {
        txBuf[i] = static_cast<uint8_t>((i * 37u + 13u) & 0xffu);
    }

    SetupTwoNodeThreadMesh(nexus, serverNode, clientNode);

    serverCtx.Initialize(*serverNode);
    listenerCtx.Initialize(*serverNode, serverCtx);
    listenSockAddr.Clear();
    listenSockAddr.SetPort(kServerPort);
    SuccessOrQuit(listenerCtx.mListener.Listen(listenSockAddr));

    clientCtx.Initialize(*clientNode);
    serverSockAddr.Clear();
    serverSockAddr.SetAddress(serverNode->Get<Mle::Mle>().GetMeshLocalEid());
    serverSockAddr.SetPort(kServerPort);

    // 1. Observe SYN / SYN-ACK options and selectively drop 1st multi-fragment Thread TCP data segment
    {
        struct SelectiveDropCtx
        {
            uint32_t mServerId;
            uint32_t mClientId;
            bool     mSynObserved;
            bool     mSynAckObserved;
            uint32_t mDataSegsSeen;
            uint32_t mDropped;
        } ctx = {serverNode->GetId(), clientNode->GetId(), false, false, 0, 0};

        nexus.SetThreadIp6ImpairmentHook(
            [](const ThreadIp6PacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                auto           *c = static_cast<SelectiveDropCtx *>(aContext);
                ParsedTcpPacket parsed;

                VerifyOrExit(ParseTcpPacket(aPacket, parsed));
                VerifyOrQuit(parsed.mChecksumValid);
                VerifyOrQuit(parsed.mOptionsValid);

                if ((aInfo.mRxNodeId == c->mServerId) && (parsed.mDstPort == kServerPort))
                {
                    if (((parsed.mFlags & kTcpFlagSyn) != 0) && ((parsed.mFlags & kTcpFlagAck) == 0))
                    {
                        VerifyOrQuit(parsed.mOptions.mHasMss);
                        VerifyOrQuit((parsed.mFlags & (kTcpFlagEce | kTcpFlagCwr)) == (kTcpFlagEce | kTcpFlagCwr));
                        c->mSynObserved = true;
                    }
                    else if (parsed.mPayload.size() == kMssPayload)
                    {
                        c->mDataSegsSeen++;
                        if (c->mDataSegsSeen == 1)
                        {
                            c->mDropped   = 1;
                            aAction.mDrop = true;
                        }
                    }
                }
                else if ((aInfo.mRxNodeId == c->mClientId) && (parsed.mSrcPort == kServerPort) &&
                         ((parsed.mFlags & (kTcpFlagSyn | kTcpFlagAck)) == (kTcpFlagSyn | kTcpFlagAck)))
                {
                    VerifyOrQuit(parsed.mOptions.mHasMss);
                    VerifyOrQuit((parsed.mFlags & kTcpFlagEce) != 0);
                    c->mSynAckObserved = true;
                }

            exit:
                return;
            },
            &ctx);

        SuccessOrQuit(clientCtx.mEndpoint.Connect(serverSockAddr, OT_TCP_CONNECT_NO_FAST_OPEN));
        nexus.AdvanceTime(500);
        VerifyOrQuit(ctx.mSynObserved);
        VerifyOrQuit(ctx.mSynAckObserved);
        VerifyOrQuit(listenerCtx.mAcceptDone);
        VerifyOrQuit(serverCtx.mEstablished);
        VerifyOrQuit(clientCtx.mEstablished);

        ClearAllBytes(sendBuffer);
        sendBuffer.mData   = txBuf;
        sendBuffer.mLength = kMssPayload;
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuffer, 0));

        nexus.AdvanceTime(150);
        VerifyOrQuit(ctx.mDataSegsSeen == 1);
        VerifyOrQuit(ctx.mDropped == 1);
        VerifyOrQuit(serverCtx.mReceivedLength == 0);
        VerifyOrQuit(!clientCtx.mSendDone);

        nexus.AdvanceTime(5000);
        VerifyOrQuit(ctx.mDataSegsSeen >= 2);
        VerifyOrQuit(clientCtx.mSendDone);
        VerifyOrQuit(serverCtx.mReceivedLength == kMssPayload);
        VerifyOrQuit(memcmp(serverCtx.mReceivedData, txBuf, kMssPayload) == 0);
    }

    // 2. Reorder and delay specific Thread-to-Thread TCP segments (2 full MSS segments back-to-back)
    {
        struct ReorderCtx
        {
            uint32_t mServerId;
            uint32_t mClientId;
            uint32_t mDataSegsSeen;
            uint32_t mFirstSeq;
            uint32_t mSecondSeq;
            bool     mSackObserved;
        } ctx = {serverNode->GetId(), clientNode->GetId(), 0, 0, 0, false};

        serverCtx.mReceivedLength = 0;
        clientCtx.mSendDone       = false;

        nexus.SetThreadIp6ImpairmentHook(
            [](const ThreadIp6PacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                auto           *c = static_cast<ReorderCtx *>(aContext);
                ParsedTcpPacket parsed;

                VerifyOrExit(ParseTcpPacket(aPacket, parsed));

                if ((aInfo.mRxNodeId == c->mServerId) && (parsed.mDstPort == kServerPort) && !parsed.mPayload.empty())
                {
                    c->mDataSegsSeen++;
                    if (c->mDataSegsSeen == 1)
                    {
                        c->mFirstSeq     = parsed.mSeq;
                        aAction.mDelayUs = 60000;
                    }
                    else if (c->mDataSegsSeen == 2)
                    {
                        c->mSecondSeq = parsed.mSeq;
                    }
                }
                else if ((aInfo.mRxNodeId == c->mClientId) && (parsed.mSrcPort == kServerPort) &&
                         !parsed.mOptions.mSackBlocks.empty())
                {
                    c->mSackObserved = true;
                }

            exit:
                return;
            },
            &ctx);

        ClearAllBytes(sendBuffer);
        sendBuffer.mData   = txBuf;
        sendBuffer.mLength = kTwoSegBytes;
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuffer, 0));

        nexus.AdvanceTime(30);
        VerifyOrQuit(ctx.mDataSegsSeen == 2);
        VerifyOrQuit(SerialNumber::IsGreater(ctx.mSecondSeq, ctx.mFirstSeq));
        VerifyOrQuit(serverCtx.mReceivedLength == 0);
        VerifyOrQuit(ctx.mSackObserved);

        nexus.AdvanceTime(70);
        VerifyOrQuit(ctx.mDataSegsSeen == 2);
        VerifyOrQuit(clientCtx.mSendDone);
        VerifyOrQuit(serverCtx.mReceivedLength == kTwoSegBytes);
        VerifyOrQuit(memcmp(serverCtx.mReceivedData, txBuf, kTwoSegBytes) == 0);
    }

    // 3. Duplicate a Thread-to-Thread TCP segment (verify no recursion and duplicate delivery at scheduled time)
    {
        static const char kDupPayload[] = "thread-ip6-dup-segment";

        struct DupTcpCtx
        {
            Core                 *mCore;
            uint32_t              mServerId;
            uint32_t              mClientId;
            uint32_t              mDataSegsSeen;
            std::vector<uint64_t> mAckTimesUs;
        } ctx = {&nexus, serverNode->GetId(), clientNode->GetId(), 0, {}};

        serverCtx.mReceivedLength = 0;
        clientCtx.mSendDone       = false;

        nexus.SetThreadIp6ImpairmentHook(
            [](const ThreadIp6PacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                auto           *c = static_cast<DupTcpCtx *>(aContext);
                ParsedTcpPacket parsed;

                VerifyOrExit(ParseTcpPacket(aPacket, parsed));

                if ((aInfo.mRxNodeId == c->mServerId) && (parsed.mDstPort == kServerPort) && !parsed.mPayload.empty())
                {
                    c->mDataSegsSeen++;
                    aAction.mDelayUs          = 0;
                    aAction.mDuplicate        = true;
                    aAction.mDuplicateDelayUs = 150000;
                }
                else if ((aInfo.mRxNodeId == c->mClientId) && (parsed.mSrcPort == kServerPort) &&
                         ((parsed.mFlags & kTcpFlagAck) != 0) && parsed.mPayload.empty())
                {
                    c->mAckTimesUs.push_back(c->mCore->GetNowMicro64());
                }

            exit:
                return;
            },
            &ctx);

        {
            uint64_t tStart = nexus.GetNowMicro64();

            ClearAllBytes(sendBuffer);
            sendBuffer.mData   = reinterpret_cast<const uint8_t *>(kDupPayload);
            sendBuffer.mLength = sizeof(kDupPayload) - 1;
            SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuffer, 0));

            // Primary segment delivers and triggers delayed ACK (~100 ms) before the 150 ms duplicate arrives.
            nexus.AdvanceTime(120);
            VerifyOrQuit(ctx.mDataSegsSeen == 1);
            VerifyOrQuit(clientCtx.mSendDone);
            VerifyOrQuit(serverCtx.mReceivedLength == sizeof(kDupPayload) - 1);
            VerifyOrQuit(memcmp(serverCtx.mReceivedData, kDupPayload, sizeof(kDupPayload) - 1) == 0);
            VerifyOrQuit(ctx.mAckTimesUs.size() == 1);

            nexus.AdvanceTime(100);
            VerifyOrQuit(ctx.mDataSegsSeen == 1);
            VerifyOrQuit(serverCtx.mReceivedLength == sizeof(kDupPayload) - 1);
            VerifyOrQuit(ctx.mAckTimesUs.size() >= 2);
            VerifyOrQuit(ctx.mAckTimesUs[1] >= tStart + 150000);
        }
    }

    // 4. In-place IPv6 ECN CE (0b11) marking on Thread-to-Thread TCP -> server echoes ECE -> client sets CWR
    {
        static const char kEcnMsg1[] = "ecn-ce-trigger";
        static const char kEcnMsg2[] = "ecn-cwr-follow";

        struct EcnCtx
        {
            uint32_t mServerId;
            uint32_t mClientId;
            bool     mMarkedCe;
            bool     mEceObserved;
            bool     mCwrObserved;
        } ctx = {serverNode->GetId(), clientNode->GetId(), false, false, false};

        serverCtx.mReceivedLength = 0;
        clientCtx.mSendDone       = false;

        nexus.SetThreadIp6ImpairmentHook(
            [](const ThreadIp6PacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aAction);

                auto           *c = static_cast<EcnCtx *>(aContext);
                ParsedTcpPacket parsed;

                VerifyOrExit(ParseTcpPacket(aPacket, parsed));

                if ((aInfo.mRxNodeId == c->mServerId) && (parsed.mDstPort == kServerPort) && !parsed.mPayload.empty())
                {
                    if (!c->mMarkedCe)
                    {
                        VerifyOrQuit(parsed.mEcn == Ip6::kEcnCapable0);
                        VerifyOrQuit(SetIp6Ecn(aPacket, Ip6::kEcnMarked));
                        c->mMarkedCe = true;
                    }
                    else if ((parsed.mFlags & kTcpFlagCwr) != 0)
                    {
                        c->mCwrObserved = true;
                    }
                }
                else if ((aInfo.mRxNodeId == c->mClientId) && (parsed.mSrcPort == kServerPort) &&
                         ((parsed.mFlags & kTcpFlagEce) != 0))
                {
                    c->mEceObserved = true;
                }

            exit:
                return;
            },
            &ctx);

        ClearAllBytes(sendBuffer);
        sendBuffer.mData   = reinterpret_cast<const uint8_t *>(kEcnMsg1);
        sendBuffer.mLength = sizeof(kEcnMsg1) - 1;
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuffer, 0));

        nexus.AdvanceTime(500);
        VerifyOrQuit(ctx.mMarkedCe);
        VerifyOrQuit(ctx.mEceObserved);
        VerifyOrQuit(clientCtx.mSendDone);
        VerifyOrQuit(serverCtx.mReceivedLength == sizeof(kEcnMsg1) - 1);
        VerifyOrQuit(memcmp(serverCtx.mReceivedData, kEcnMsg1, sizeof(kEcnMsg1) - 1) == 0);

        serverCtx.mReceivedLength = 0;
        clientCtx.mSendDone       = false;

        ClearAllBytes(sendBuffer);
        sendBuffer.mData   = reinterpret_cast<const uint8_t *>(kEcnMsg2);
        sendBuffer.mLength = sizeof(kEcnMsg2) - 1;
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuffer, 0));

        nexus.AdvanceTime(500);
        VerifyOrQuit(ctx.mCwrObserved);
        VerifyOrQuit(clientCtx.mSendDone);
        VerifyOrQuit(serverCtx.mReceivedLength == sizeof(kEcnMsg2) - 1);
        VerifyOrQuit(memcmp(serverCtx.mReceivedData, kEcnMsg2, sizeof(kEcnMsg2) - 1) == 0);
    }

    // 5. Empty/oversized mutations drop cleanly, mDrop suppresses mDuplicate, deferred/dup deliveries do not recurse
    {
        struct MutationAndDupCtx
        {
            uint32_t mServerId;
            uint16_t mEchoId;
            uint32_t mMode;
            uint32_t mHookHits;
        } ctx = {serverNode->GetId(), 0x5101, 0, 0};

        struct EchoRxTracker
        {
            Core                 *mCore;
            uint16_t              mEchoId;
            std::vector<uint64_t> mRxTimesUs;
        } tracker = {&nexus, 0x5101, {}};

        Ip6::Icmp::Handler icmpHandler(
            [](void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo,
               const otIcmp6Header *aIcmpHeader) {
                OT_UNUSED_VARIABLE(aMessage);
                OT_UNUSED_VARIABLE(aMessageInfo);

                auto *t = static_cast<EchoRxTracker *>(aContext);

                if ((aIcmpHeader->mType == OT_ICMP6_TYPE_ECHO_REQUEST) &&
                    (BigEndian::HostSwap16(aIcmpHeader->mData.m16[0]) == t->mEchoId))
                {
                    t->mRxTimesUs.push_back(t->mCore->GetNowMicro64());
                }
            },
            &tracker);

        uint64_t tStart;

        SuccessOrQuit(serverNode->Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

        nexus.SetThreadIp6ImpairmentHook(
            [](const ThreadIp6PacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                auto *c = static_cast<MutationAndDupCtx *>(aContext);

                if ((aInfo.mRxNodeId == c->mServerId) && IsIcmpEchoRequestPacket(aPacket, c->mEchoId))
                {
                    c->mHookHits++;

                    switch (c->mMode)
                    {
                    case 0:
                        aPacket.clear();
                        break;
                    case 1:
                        aPacket.resize(65536, 0xaa);
                        break;
                    case 2:
                        aAction.mDrop             = true;
                        aAction.mDuplicate        = true;
                        aAction.mDuplicateDelayUs = 10000;
                        break;
                    case 3:
                        aAction.mDelayUs          = 25000;
                        aAction.mDuplicate        = true;
                        aAction.mDuplicateDelayUs = 15000;
                        break;
                    case 4:
                        aAction.mDelayUs          = 0;
                        aAction.mDuplicate        = true;
                        aAction.mDuplicateDelayUs = 0;
                        break;
                    default:
                        break;
                    }
                }
            },
            &ctx);

        clientNode->SendEchoRequest(serverNode->Get<Mle::Mle>().GetMeshLocalEid(), ctx.mEchoId);
        nexus.AdvanceTime(50);
        VerifyOrQuit(ctx.mHookHits == 1);
        VerifyOrQuit(tracker.mRxTimesUs.empty());

        ctx.mMode     = 1;
        ctx.mHookHits = 0;
        clientNode->SendEchoRequest(serverNode->Get<Mle::Mle>().GetMeshLocalEid(), ctx.mEchoId);
        nexus.AdvanceTime(50);
        VerifyOrQuit(ctx.mHookHits == 1);
        VerifyOrQuit(tracker.mRxTimesUs.empty());

        ctx.mMode     = 2;
        ctx.mHookHits = 0;
        clientNode->SendEchoRequest(serverNode->Get<Mle::Mle>().GetMeshLocalEid(), ctx.mEchoId);
        nexus.AdvanceTime(50);
        VerifyOrQuit(ctx.mHookHits == 1);
        VerifyOrQuit(tracker.mRxTimesUs.empty());

        ctx.mMode     = 3;
        ctx.mHookHits = 0;
        tStart        = nexus.GetNowMicro64();
        clientNode->SendEchoRequest(serverNode->Get<Mle::Mle>().GetMeshLocalEid(), ctx.mEchoId);
        nexus.AdvanceTime(60);
        VerifyOrQuit(ctx.mHookHits == 1);
        VerifyOrQuit(tracker.mRxTimesUs.size() == 2);
        VerifyOrQuit(tracker.mRxTimesUs[0] >= tStart + 25000);
        VerifyOrQuit(tracker.mRxTimesUs[1] == tracker.mRxTimesUs[0] + 15000);

        ctx.mMode     = 4;
        ctx.mHookHits = 0;
        tracker.mRxTimesUs.clear();
        clientNode->SendEchoRequest(serverNode->Get<Mle::Mle>().GetMeshLocalEid(), ctx.mEchoId);
        nexus.AdvanceTime(20);
        VerifyOrQuit(ctx.mHookHits == 1);
        VerifyOrQuit(tracker.mRxTimesUs.size() == 2);
        VerifyOrQuit(tracker.mRxTimesUs[1] == tracker.mRxTimesUs[0]);

        SuccessOrQuit(serverNode->Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));
    }

    nexus.SetThreadIp6ImpairmentHook(nullptr);
    SuccessOrQuit(serverCtx.mEndpoint.Deinitialize());
    SuccessOrQuit(clientCtx.mEndpoint.Deinitialize());
    SuccessOrQuit(listenerCtx.mListener.Deinitialize());
}

static void TestThreadIp6ImpairmentLifecycle(void)
{
    static constexpr uint16_t kEchoId = 0x6101;

    Core  nexus;
    Node *leader;
    Node *client;

    Log("---------------------------------------------------------------------------------------");
    Log("TestThreadIp6ImpairmentLifecycle");

    // 1. External cancellation: SetNodePowered(false), Node::Reset(), RemoveNode(), Core::Reset()
    {
        struct DelayEchoCtx
        {
            uint32_t mRxId;
            uint32_t mScheduled;
        } delayCtx = {kInvalidNodeId, 0};

        struct CountRxCtx
        {
            uint32_t mCount;
        } rxCtx = {0};

        Ip6::Icmp::Handler countHandler(
            [](void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo,
               const otIcmp6Header *aIcmpHeader) {
                OT_UNUSED_VARIABLE(aMessage);
                OT_UNUSED_VARIABLE(aMessageInfo);

                if ((aIcmpHeader->mType == OT_ICMP6_TYPE_ECHO_REQUEST) &&
                    (BigEndian::HostSwap16(aIcmpHeader->mData.m16[0]) == kEchoId))
                {
                    static_cast<CountRxCtx *>(aContext)->mCount++;
                }
            },
            &rxCtx);

        SetupTwoNodeThreadMesh(nexus, leader, client);
        delayCtx.mRxId = client->GetId();

        nexus.SetThreadIp6ImpairmentHook(
            [](const ThreadIp6PacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                auto *c = static_cast<DelayEchoCtx *>(aContext);

                if ((aInfo.mRxNodeId == c->mRxId) && IsIcmpEchoRequestPacket(aPacket, kEchoId))
                {
                    c->mScheduled++;
                    aAction.mDelayUs          = 60000;
                    aAction.mDuplicate        = true;
                    aAction.mDuplicateDelayUs = 10000;
                }
            },
            &delayCtx);

        // 1a. External SetNodePowered(false) + power back on before delivery cancels primary and duplicate.
        SuccessOrQuit(client->Get<Ip6::Icmp>().RegisterHandler(countHandler));
        leader->SendEchoRequest(client->Get<Mle::Mle>().GetMeshLocalEid(), kEchoId);
        nexus.AdvanceTime(10);
        VerifyOrQuit(delayCtx.mScheduled == 1);
        VerifyOrQuit(rxCtx.mCount == 0);

        SuccessOrQuit(nexus.SetNodePowered(client->GetId(), false));
        SuccessOrQuit(nexus.SetNodePowered(client->GetId(), true));
        EnableTrelMdnsIfNeeded(*client);
        SuccessOrQuit(client->Get<Ip6::Icmp>().RegisterHandler(countHandler));
        nexus.AdvanceTime(100);
        VerifyOrQuit(rxCtx.mCount == 0);

        client->Get<ThreadNetif>().Up();
        SuccessOrQuit(client->Get<Mle::Mle>().Start());
        nexus.AdvanceTime(kAttachAsChildTime);
        VerifyOrQuit(client->Get<Mle::Mle>().IsChild());

        // 1b. External Node::Reset() while delayed Thread IPv6 packet is in flight.
        delayCtx.mScheduled = 0;
        leader->SendEchoRequest(client->Get<Mle::Mle>().GetMeshLocalEid(), kEchoId);
        nexus.AdvanceTime(10);
        VerifyOrQuit(delayCtx.mScheduled == 1);

        client->Reset();
        EnableTrelMdnsIfNeeded(*client);
        SuccessOrQuit(client->Get<Ip6::Icmp>().RegisterHandler(countHandler));
        nexus.AdvanceTime(100);
        VerifyOrQuit(rxCtx.mCount == 0);

        client->Get<ThreadNetif>().Up();
        SuccessOrQuit(client->Get<Mle::Mle>().Start());
        nexus.AdvanceTime(kAttachAsChildTime);
        VerifyOrQuit(client->Get<Mle::Mle>().IsChild());

        // 1c. External RemoveNode() while delayed Thread IPv6 packet is in flight.
        delayCtx.mScheduled = 0;
        leader->SendEchoRequest(client->Get<Mle::Mle>().GetMeshLocalEid(), kEchoId);
        nexus.AdvanceTime(10);
        VerifyOrQuit(delayCtx.mScheduled == 1);

        SuccessOrQuit(nexus.RemoveNode(client->GetId()));
        nexus.AdvanceTime(100);

        // 1d. External Core::Reset() while delayed Thread IPv6 packet is in flight cancels events and clears hook.
        {
            Node    *client2 = &nexus.CreateNode();
            uint64_t nextEventUs;

            client2->SetPosition(5.0f, 0.0f, 0.0f);
            EnableTrelMdnsIfNeeded(*client2);
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
            AllowLinkBetween(*leader, *client2);
#endif
            client2->Join(*leader, Node::kAsMed);
            nexus.AdvanceTime(kAttachAsChildTime);
            VerifyOrQuit(client2->Get<Mle::Mle>().IsChild());

            delayCtx.mRxId      = client2->GetId();
            delayCtx.mScheduled = 0;
            leader->SendEchoRequest(client2->Get<Mle::Mle>().GetMeshLocalEid(), kEchoId);
            nexus.AdvanceTime(10);
            VerifyOrQuit(delayCtx.mScheduled == 1);
            VerifyOrQuit(nexus.GetScheduler().GetNextEventTimeUs(nextEventUs));

            nexus.Reset();
            VerifyOrQuit(!nexus.GetScheduler().GetNextEventTimeUs(nextEventUs));
            nexus.AdvanceTime(100);
        }
    }

    // 2. Reentrant lifecycle mutations from inside ThreadIp6ImpairmentHook:
    //    SetNodePowered(false), power-cycle, Node::Reset(), RemoveNode()+recreate, Core::Reset()
    {
        enum ReentrantMode : uint8_t
        {
            kModePowerOff,
            kModePowerCycle,
            kModeNodeReset,
            kModeRemoveAndRecreate,
            kModeCoreReset,
        };

        struct ReentrantCtx
        {
            Core         *mCore;
            uint32_t      mRxId;
            ReentrantMode mMode;
            uint64_t      mActionDelayUs;
            bool          mTriggered;
            uint32_t      mRxCount;
        };

        for (uint8_t modeIdx = 0; modeIdx <= kModeCoreReset; modeIdx++)
        {
            for (uint64_t delayUs : {uint64_t{0}, uint64_t{20000}})
            {
                ReentrantCtx ctx{&nexus, kInvalidNodeId, static_cast<ReentrantMode>(modeIdx), delayUs, false, 0};

                Ip6::Icmp::Handler countHandler(
                    [](void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo,
                       const otIcmp6Header *aIcmpHeader) {
                        OT_UNUSED_VARIABLE(aMessage);
                        OT_UNUSED_VARIABLE(aMessageInfo);

                        if ((aIcmpHeader->mType == OT_ICMP6_TYPE_ECHO_REQUEST) &&
                            (BigEndian::HostSwap16(aIcmpHeader->mData.m16[0]) == kEchoId))
                        {
                            static_cast<ReentrantCtx *>(aContext)->mRxCount++;
                        }
                    },
                    &ctx);

                uint64_t resetBefore;

                nexus.Reset();
                SetupTwoNodeThreadMesh(nexus, leader, client);
                ctx.mRxId   = client->GetId();
                resetBefore = client->GetResetCount();
                SuccessOrQuit(client->Get<Ip6::Icmp>().RegisterHandler(countHandler));

                nexus.SetThreadIp6ImpairmentHook(
                    [](const ThreadIp6PacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction,
                       void *aContext) {
                        auto *c = static_cast<ReentrantCtx *>(aContext);

                        if (!c->mTriggered && (aInfo.mRxNodeId == c->mRxId) &&
                            IsIcmpEchoRequestPacket(aPacket, kEchoId))
                        {
                            c->mTriggered             = true;
                            aAction.mDelayUs          = c->mActionDelayUs;
                            aAction.mDuplicate        = true;
                            aAction.mDuplicateDelayUs = 10000;

                            switch (c->mMode)
                            {
                            case kModePowerOff:
                                SuccessOrQuit(c->mCore->SetNodePowered(c->mRxId, false));
                                break;

                            case kModePowerCycle:
                                SuccessOrQuit(c->mCore->SetNodePowered(c->mRxId, false));
                                SuccessOrQuit(c->mCore->SetNodePowered(c->mRxId, true));
                                break;

                            case kModeNodeReset:
                            {
                                Node *rx = c->mCore->FindNodeById(c->mRxId);

                                VerifyOrQuit(rx != nullptr);
                                rx->Reset();
                                break;
                            }

                            case kModeRemoveAndRecreate:
                            {
                                Node *recreated = nullptr;

                                SuccessOrQuit(c->mCore->RemoveNode(c->mRxId));
                                SuccessOrQuit(c->mCore->CreateNodeWithId(c->mRxId, recreated));
                                VerifyOrQuit(recreated != nullptr);
                                break;
                            }

                            case kModeCoreReset:
                                c->mCore->Reset();
                                break;
                            }
                        }
                    },
                    &ctx);

                leader->SendEchoRequest(client->Get<Mle::Mle>().GetMeshLocalEid(), kEchoId);
                nexus.AdvanceTime(50);

                VerifyOrQuit(ctx.mTriggered);
                VerifyOrQuit(ctx.mRxCount == 0);

                switch (ctx.mMode)
                {
                case kModePowerOff:
                    VerifyOrQuit(!client->IsPowered());
                    VerifyOrQuit(client->GetResetCount() == resetBefore + 1);
                    SuccessOrQuit(nexus.SetNodePowered(ctx.mRxId, true));
                    SuccessOrQuit(client->Get<Ip6::Icmp>().RegisterHandler(countHandler));
                    nexus.AdvanceTime(50);
                    VerifyOrQuit(ctx.mRxCount == 0);
                    SuccessOrQuit(client->Get<Ip6::Icmp>().UnregisterHandler(countHandler));
                    break;

                case kModePowerCycle:
                    VerifyOrQuit(client->IsPowered());
                    VerifyOrQuit(client->GetResetCount() == resetBefore + 2);
                    SuccessOrQuit(client->Get<Ip6::Icmp>().RegisterHandler(countHandler));
                    nexus.AdvanceTime(50);
                    VerifyOrQuit(ctx.mRxCount == 0);
                    SuccessOrQuit(client->Get<Ip6::Icmp>().UnregisterHandler(countHandler));
                    break;

                case kModeNodeReset:
                    VerifyOrQuit(client->IsPowered());
                    VerifyOrQuit(client->GetResetCount() == resetBefore + 1);
                    SuccessOrQuit(client->Get<Ip6::Icmp>().RegisterHandler(countHandler));
                    nexus.AdvanceTime(50);
                    VerifyOrQuit(ctx.mRxCount == 0);
                    SuccessOrQuit(client->Get<Ip6::Icmp>().UnregisterHandler(countHandler));
                    break;

                case kModeRemoveAndRecreate:
                {
                    Node *recreated = nexus.FindNodeById(ctx.mRxId);

                    VerifyOrQuit(recreated != nullptr);
                    SuccessOrQuit(recreated->Get<Ip6::Icmp>().RegisterHandler(countHandler));
                    nexus.AdvanceTime(50);
                    VerifyOrQuit(ctx.mRxCount == 0);
                    SuccessOrQuit(recreated->Get<Ip6::Icmp>().UnregisterHandler(countHandler));
                    break;
                }

                case kModeCoreReset:
                {
                    uint64_t nextEventUs;

                    VerifyOrQuit(nexus.GetNowMicro64() == 0);
                    VerifyOrQuit(!nexus.GetScheduler().GetNextEventTimeUs(nextEventUs));
                    VerifyOrQuit(nexus.GetNodes().IsEmpty());
                    break;
                }
                }
            }
        }
    }

    // 3. Reentrant power-off during immediate primary delivery cancels the scheduled delayed duplicate
    {
        struct PowerOffOnPrimaryCtx
        {
            Core    *mCore;
            uint32_t mRxId;
            uint32_t mRxCount;
        } ctx = {&nexus, kInvalidNodeId, 0};

        Ip6::Icmp::Handler powerOffHandler(
            [](void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo,
               const otIcmp6Header *aIcmpHeader) {
                OT_UNUSED_VARIABLE(aMessage);
                OT_UNUSED_VARIABLE(aMessageInfo);

                auto *c = static_cast<PowerOffOnPrimaryCtx *>(aContext);

                if ((aIcmpHeader->mType == OT_ICMP6_TYPE_ECHO_REQUEST) &&
                    (BigEndian::HostSwap16(aIcmpHeader->mData.m16[0]) == kEchoId))
                {
                    c->mRxCount++;
                    if (c->mRxCount == 1)
                    {
                        SuccessOrQuit(c->mCore->SetNodePowered(c->mRxId, false));
                    }
                }
            },
            &ctx);

        nexus.Reset();
        SetupTwoNodeThreadMesh(nexus, leader, client);
        ctx.mRxId = client->GetId();
        SuccessOrQuit(client->Get<Ip6::Icmp>().RegisterHandler(powerOffHandler));

        nexus.SetThreadIp6ImpairmentHook(
            [](const ThreadIp6PacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                auto *c = static_cast<PowerOffOnPrimaryCtx *>(aContext);

                if ((aInfo.mRxNodeId == c->mRxId) && IsIcmpEchoRequestPacket(aPacket, kEchoId))
                {
                    aAction.mDelayUs          = 0;
                    aAction.mDuplicate        = true;
                    aAction.mDuplicateDelayUs = 20000;
                }
            },
            &ctx);

        leader->SendEchoRequest(client->Get<Mle::Mle>().GetMeshLocalEid(), kEchoId);
        nexus.AdvanceTime(5);
        VerifyOrQuit(ctx.mRxCount == 1);
        VerifyOrQuit(!client->IsPowered());

        SuccessOrQuit(nexus.SetNodePowered(ctx.mRxId, true));
        SuccessOrQuit(client->Get<Ip6::Icmp>().RegisterHandler(powerOffHandler));
        nexus.AdvanceTime(50);
        VerifyOrQuit(ctx.mRxCount == 1);
        SuccessOrQuit(client->Get<Ip6::Icmp>().UnregisterHandler(powerOffHandler));
    }
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestTcpWirePacketUtils();
    ot::Nexus::TestInfraIfImpairment();
    ot::Nexus::TestRawIp6TapAndInject();
    ot::Nexus::TestTcpOverInfraIfDropAndReorder();
    ot::Nexus::TestThreadIp6Impairment();
    ot::Nexus::TestThreadIp6ImpairmentLifecycle();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    ot::Nexus::TestRadioImpairment(ot::Nexus::RadioModel::kInstantDefault);
    ot::Nexus::TestRadioImpairment(ot::Nexus::RadioModel::kMutualInterference);
    ot::Nexus::TestThreadTcpUnderRadioImpairment();
    ot::Nexus::TestRadioTxReentrantPowerCycle(ot::Nexus::RadioModel::kInstantDefault);
    ot::Nexus::TestRadioTxReentrantPowerCycle(ot::Nexus::RadioModel::kMutualInterference);
    ot::Nexus::TestScheduledTxReentrantDisableEnable(ot::Nexus::RadioModel::kInstantDefault);
    ot::Nexus::TestScheduledTxReentrantDisableEnable(ot::Nexus::RadioModel::kMutualInterference);
#endif
    printf("All tests passed\n");
    return 0;
}
