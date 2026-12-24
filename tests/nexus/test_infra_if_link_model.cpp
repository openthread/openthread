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
#include "common/numeric_limits.hpp"
#include "net/tcp6.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kInfraIfIndex     = 1;
static constexpr uint32_t kFormNetworkTime  = 13 * 1000;
static constexpr uint32_t kAttachAsFedTime  = 5 * 1000;
static constexpr uint32_t kBrActionTime     = 20 * 1000;
static constexpr uint16_t kTestUdpPort      = 40000;
static constexpr uint16_t kTestTcpPort      = 41000;
static constexpr uint16_t kEchoId           = 0x5678;
static constexpr uint16_t kIp6UdpHeaderSize = sizeof(Ip6::Header) + sizeof(Ip6::UdpHeader);

struct EchoReplyTracker
{
    uint32_t mCount       = 0;
    uint16_t mLastId      = 0;
    uint64_t mLastReplyUs = 0;

    static void HandleReply(void *aContext, const Ip6::Address &aSource, uint16_t aId, uint16_t aSequence)
    {
        OT_UNUSED_VARIABLE(aSource);
        OT_UNUSED_VARIABLE(aSequence);

        EchoReplyTracker *tracker = static_cast<EchoReplyTracker *>(aContext);

        VerifyOrQuit(tracker != nullptr);
        tracker->mCount++;
        tracker->mLastId      = aId;
        tracker->mLastReplyUs = Core::Get().GetNowMicro64();
    }
};

struct UdpArrival
{
    uint32_t mSeq;
    uint64_t mTimeUs;

    bool operator==(const UdpArrival &aOther) const { return (mSeq == aOther.mSeq) && (mTimeUs == aOther.mTimeUs); }
};

struct UdpCaptureContext
{
    uint32_t                mTargetNodeId = kInvalidNodeId;
    std::vector<UdpArrival> mArrivals;
};

static UdpCaptureContext *sUdpCaptureA = nullptr;
static UdpCaptureContext *sUdpCaptureB = nullptr;

static bool HandleTestUdpHook(Instance &aInstance, Message &aMessage, const Ip6::MessageInfo &aMessageInfo)
{
    bool               handled = false;
    uint32_t           nodeId  = Node::From(&aInstance).GetId();
    UdpCaptureContext *ctx     = nullptr;

    VerifyOrExit(aMessageInfo.GetSockPort() == kTestUdpPort);

    if ((sUdpCaptureA != nullptr) && (sUdpCaptureA->mTargetNodeId == nodeId))
    {
        ctx = sUdpCaptureA;
    }
    else if ((sUdpCaptureB != nullptr) && (sUdpCaptureB->mTargetNodeId == nodeId))
    {
        ctx = sUdpCaptureB;
    }

    VerifyOrExit(ctx != nullptr);

    {
        uint32_t seqBe = 0;
        uint32_t seq;

        SuccessOrQuit(aMessage.Read(aMessage.GetOffset(), seqBe));
        seq = BigEndian::HostSwap32(seqBe);
        ctx->mArrivals.push_back(UdpArrival{seq, Core::Get().GetNowMicro64()});
        handled = true;
    }

exit:
    return handled;
}

static void SendSeqUdp(Node               &aSender,
                       const Ip6::Address &aSrcAddr,
                       const Ip6::Address &aDstAddr,
                       uint32_t            aSeq,
                       uint16_t            aTotalIp6Bytes)
{
    uint16_t payloadLen;
    Message *message;
    uint32_t seqBe = BigEndian::HostSwap32(aSeq);

    VerifyOrQuit(aTotalIp6Bytes >= (kIp6UdpHeaderSize + sizeof(uint32_t)));
    payloadLen = aTotalIp6Bytes - kIp6UdpHeaderSize;

    message = aSender.Get<MessagePool>().Allocate(Message::kTypeIp6);
    VerifyOrQuit(message != nullptr);
    SuccessOrQuit(message->Append(seqBe));

    if (payloadLen > sizeof(uint32_t))
    {
        SuccessOrQuit(message->IncreaseLength(payloadLen - sizeof(uint32_t)));
    }

    aSender.mInfraIf.SendUdp(aSrcAddr, aDstAddr, kTestUdpPort, kTestUdpPort, *message);
}

struct Ip6CaptureEntry
{
    uint32_t mSeq;
    uint64_t mTimeUs;
    Ip6::Ecn mEcn;
    uint8_t  mDscp;
    uint32_t mFlow;
};

struct Ip6CaptureContext
{
    std::vector<Ip6CaptureEntry> mEntries;

    static bool HandleIp6(Instance &aInstance, Message &aMessage, void *aContext)
    {
        OT_UNUSED_VARIABLE(aInstance);

        bool               handled = false;
        Ip6CaptureContext *ctx     = static_cast<Ip6CaptureContext *>(aContext);
        Ip6::Headers       headers;

        VerifyOrQuit(ctx != nullptr);
        VerifyOrExit(headers.ParseFrom(aMessage) == kErrorNone);
        VerifyOrExit(headers.IsUdp() && (headers.GetDestinationPort() == kTestUdpPort));

        {
            Ip6::MessageInfo messageInfo;
            uint32_t         seqBe = 0;

            messageInfo.Clear();
            messageInfo.SetPeerAddr(headers.GetSourceAddress());
            messageInfo.SetSockAddr(headers.GetDestinationAddress());
            aMessage.SetOffset(sizeof(Ip6::Header));
            SuccessOrQuit(Checksum::VerifyMessageChecksum(aMessage, messageInfo, Ip6::kProtoUdp));

            SuccessOrQuit(aMessage.Read(kIp6UdpHeaderSize, seqBe));
            ctx->mEntries.push_back(Ip6CaptureEntry{
                BigEndian::HostSwap32(seqBe),
                Core::Get().GetNowMicro64(),
                headers.GetEcn(),
                headers.GetIp6Header().GetDscp(),
                headers.GetIp6Header().GetFlow(),
            });
            handled = true;
        }

    exit:
        return handled;
    }
};

static std::vector<uint8_t> BuildRawSeqUdpPacket(Node               &aHelperNode,
                                                 const Ip6::Address &aSrcAddr,
                                                 const Ip6::Address &aDstAddr,
                                                 uint32_t            aSeq,
                                                 uint16_t            aTotalIp6Bytes,
                                                 Ip6::Ecn            aEcn,
                                                 uint8_t             aDscp,
                                                 uint32_t            aFlow)
{
    uint16_t             payloadLen;
    OwnedPtr<Message>    message;
    Ip6::Header          ip6Header;
    Ip6::UdpHeader       udpHeader;
    uint32_t             seqBe = BigEndian::HostSwap32(aSeq);
    std::vector<uint8_t> rawPacket;

    VerifyOrQuit(aTotalIp6Bytes >= (kIp6UdpHeaderSize + sizeof(uint32_t)));
    payloadLen = aTotalIp6Bytes - kIp6UdpHeaderSize;

    message.Reset(aHelperNode.Get<MessagePool>().Allocate(Message::kTypeIp6));
    VerifyOrQuit(message != nullptr);
    SuccessOrQuit(message->Append(seqBe));

    if (payloadLen > sizeof(uint32_t))
    {
        SuccessOrQuit(message->IncreaseLength(static_cast<uint16_t>(payloadLen - sizeof(uint32_t))));
    }

    udpHeader.SetSourcePort(kTestUdpPort);
    udpHeader.SetDestinationPort(kTestUdpPort);
    udpHeader.SetLength(static_cast<uint16_t>(sizeof(Ip6::UdpHeader) + payloadLen));
    udpHeader.SetChecksum(0);

    SuccessOrQuit(message->Prepend(udpHeader));
    message->SetOffset(0);
    Checksum::UpdateMessageChecksum(*message, aSrcAddr, aDstAddr, Ip6::kProtoUdp);

    ip6Header.Clear();
    ip6Header.InitVersionTrafficClassFlow();
    ip6Header.SetDscp(aDscp);
    ip6Header.SetEcn(aEcn);
    ip6Header.SetFlow(aFlow);
    ip6Header.SetPayloadLength(static_cast<uint16_t>(sizeof(Ip6::UdpHeader) + payloadLen));
    ip6Header.SetNextHeader(Ip6::kProtoUdp);
    ip6Header.SetHopLimit(64);
    ip6Header.SetSource(aSrcAddr);
    ip6Header.SetDestination(aDstAddr);

    SuccessOrQuit(message->Prepend(ip6Header));
    rawPacket.resize(message->GetLength());
    VerifyOrQuit(message->ReadBytes(0, rawPacket.data(), static_cast<uint16_t>(rawPacket.size())) == rawPacket.size());

    return rawPacket;
}

static void SendSeqUdpWithEcn(Node               &aSender,
                              const Ip6::Address &aSrcAddr,
                              const Ip6::Address &aDstAddr,
                              uint32_t            aSeq,
                              uint16_t            aTotalIp6Bytes,
                              Ip6::Ecn            aEcn,
                              uint8_t             aDscp,
                              uint32_t            aFlow)
{
    std::vector<uint8_t> rawPacket =
        BuildRawSeqUdpPacket(aSender, aSrcAddr, aDstAddr, aSeq, aTotalIp6Bytes, aEcn, aDscp, aFlow);

    SuccessOrQuit(aSender.mInfraIf.SendRawIp6(rawPacket.data(), static_cast<uint16_t>(rawPacket.size())));
}

static void EnableTrelMdnsIfNeeded(Node &aNode)
{
#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    SuccessOrQuit(aNode.Get<Dns::Multicast::Core>().SetEnabled(true, kInfraIfIndex));
#else
    OT_UNUSED_VARIABLE(aNode);
#endif
}

struct ThreadIcmpTracker
{
    uint16_t mExpectedId  = 0;
    uint32_t mCount       = 0;
    uint64_t mLastReplyUs = 0;

    static void HandleIcmp(void                *aContext,
                           otMessage           *aMessage,
                           const otMessageInfo *aMessageInfo,
                           const otIcmp6Header *aIcmpHeader)
    {
        OT_UNUSED_VARIABLE(aMessage);
        OT_UNUSED_VARIABLE(aMessageInfo);

        ThreadIcmpTracker      *tracker = static_cast<ThreadIcmpTracker *>(aContext);
        const Ip6::Icmp6Header *header  = AsCoreTypePtr(aIcmpHeader);

        VerifyOrQuit(tracker != nullptr);
        VerifyOrQuit(header != nullptr);

        if ((header->GetType() == Ip6::Icmp6Header::kTypeEchoReply) && (header->GetId() == tracker->mExpectedId))
        {
            tracker->mCount++;
            tracker->mLastReplyUs = Core::Get().GetNowMicro64();
        }
    }
};

struct TcpEndpointContext
{
    void Initialize(Node &aNode)
    {
        otTcpEndpointInitializeArgs args;

        ClearAllBytes(mEndpoint);
        ClearAllBytes(mReceiveBuffer);
        mReceivedData.clear();
        mEstablished   = false;
        mEstablishedUs = 0;
        mSendDone      = false;
        mDisconnected  = false;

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
        TcpEndpointContext *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mEstablished   = true;
        context->mEstablishedUs = Core::Get().GetNowMicro64();
    }

    static void HandleSendDone(otTcpEndpoint *aEndpoint, otLinkedBuffer *aData)
    {
        OT_UNUSED_VARIABLE(aData);

        TcpEndpointContext *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());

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

        TcpEndpointContext   *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());
        const otLinkedBuffer *buffer  = nullptr;
        size_t                total   = 0;

        VerifyOrQuit(context != nullptr);

        if (aBytesAvailable > 0)
        {
            SuccessOrQuit(context->mEndpoint.ReceiveByReference(buffer));

            for (; buffer != nullptr; buffer = buffer->mNext)
            {
                context->mReceivedData.insert(context->mReceivedData.end(), buffer->mData,
                                              buffer->mData + buffer->mLength);
                total += buffer->mLength;
            }

            VerifyOrQuit(total == aBytesAvailable);
            SuccessOrQuit(context->mEndpoint.CommitReceive(total, 0));
        }
    }

    static void HandleDisconnected(otTcpEndpoint *aEndpoint, otTcpDisconnectedReason aReason)
    {
        OT_UNUSED_VARIABLE(aReason);

        TcpEndpointContext *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mDisconnected = true;
    }

    Ip6::Tcp::Endpoint   mEndpoint;
    uint8_t              mReceiveBuffer[OT_TCP_RECEIVE_BUFFER_SIZE_FEW_HOPS];
    std::vector<uint8_t> mReceivedData;
    bool                 mEstablished;
    uint64_t             mEstablishedUs;
    bool                 mSendDone;
    bool                 mDisconnected;
};

struct TcpListenerContext
{
    void Initialize(Node &aNode, TcpEndpointContext &aAcceptEndpoint)
    {
        otTcpListenerInitializeArgs args;

        ClearAllBytes(mListener);
        mAcceptEndpoint = &aAcceptEndpoint;
        mAcceptDone     = false;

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

        TcpListenerContext *context = static_cast<TcpListenerContext *>(AsCoreType(aListener).GetContext());

        VerifyOrQuit(context != nullptr);
        VerifyOrQuit(context->mAcceptEndpoint != nullptr);
        *aAcceptInto = &context->mAcceptEndpoint->mEndpoint;

        return OT_TCP_INCOMING_CONNECTION_ACTION_ACCEPT;
    }

    static void HandleAcceptDone(otTcpListener *aListener, otTcpEndpoint *aEndpoint, const otSockAddr *aPeer)
    {
        OT_UNUSED_VARIABLE(aPeer);

        TcpListenerContext *context = static_cast<TcpListenerContext *>(AsCoreType(aListener).GetContext());

        VerifyOrQuit(context != nullptr);
        VerifyOrQuit(aEndpoint == &context->mAcceptEndpoint->mEndpoint);
        context->mAcceptDone = true;
    }

    Ip6::Tcp::Listener  mListener;
    TcpEndpointContext *mAcceptEndpoint;
    bool                mAcceptDone;
};

static void TestCalcTxDurationAndParamValidation(void)
{
    InfraIfLinkModel               model(42);
    InfraIfLinkParams              params;
    InfraIfLinkModel::SubmitResult result;

    VerifyOrQuit(InfraIfLinkModel::CalcTxDurationUs(0, 1000000) == 0);
    VerifyOrQuit(InfraIfLinkModel::CalcTxDurationUs(100, 0) == 0);
    VerifyOrQuit(InfraIfLinkModel::CalcTxDurationUs(100, 800000) == 1000);
    VerifyOrQuit(InfraIfLinkModel::CalcTxDurationUs(100, 300000) == 2667);
    VerifyOrQuit(InfraIfLinkModel::CalcTxDurationUs(1500, 10000000000ULL) == 2);
    VerifyOrQuit(InfraIfLinkModel::CalcTxDurationUs(1, NumericLimits<uint64_t>::kMax) == 1);
    VerifyOrQuit(InfraIfLinkModel::CalcTxDurationUs(NumericLimits<uint32_t>::kMax, 1) ==
                 (static_cast<uint64_t>(NumericLimits<uint32_t>::kMax) * 8000000ULL));

    params.mLossRate = std::numeric_limits<double>::quiet_NaN();
    model.SetParams(params);
    VerifyOrQuit(model.GetParams().mLossRate == 0.0);

    params.mLossRate = -std::numeric_limits<double>::infinity();
    model.SetParams(params);
    VerifyOrQuit(model.GetParams().mLossRate == 0.0);

    params.mLossRate = std::numeric_limits<double>::infinity();
    model.SetParams(params);
    VerifyOrQuit(model.GetParams().mLossRate == 0.0);

    params.mLossRate = -0.25;
    model.SetParams(params);
    VerifyOrQuit(model.GetParams().mLossRate == 0.0);

    params.mLossRate = 1.5;
    model.SetParams(params);
    VerifyOrQuit(model.GetParams().mLossRate == 1.0);

    params.mLossRate = 0.25;
    model.SetParams(params);
    VerifyOrQuit(model.GetParams().mLossRate == 0.25);

    result = model.Submit(1, 100, 5000);
    VerifyOrQuit(result.mAccepted);
    VerifyOrQuit(result.mDropReason == InfraIfLinkModel::kDropNone);
    VerifyOrQuit(result.mDeliverAtUs == 5000);
    VerifyOrQuit(model.GetStats().mSubmittedPackets == 0);

    params                = InfraIfLinkParams{};
    params.mEnabled       = true;
    params.mMaxQueueBytes = 64;
    params.mLossRate      = 1.0;
    model.SetParams(params);

    result = model.Submit(1, 100, 5000);
    VerifyOrQuit(!result.mAccepted);
    VerifyOrQuit(result.mDropReason == InfraIfLinkModel::kDropQueueFull);
    VerifyOrQuit(model.GetStats().mSubmittedPackets == 1);
    VerifyOrQuit(model.GetStats().mDroppedQueueFull == 1);
    VerifyOrQuit(model.GetStats().mDroppedLoss == 0);

    model.Reset();
    params               = InfraIfLinkParams{};
    params.mEnabled      = true;
    params.mLatencyUs    = 1000;
    params.mJitterUs     = 5000;
    params.mAllowReorder = true;
    model.SetParams(params);

    {
        bool sawZeroDelay     = false;
        bool sawPositiveDelay = false;

        for (uint32_t i = 0; i < 64; i++)
        {
            uint64_t nowUs = 10000ULL + (static_cast<uint64_t>(i) * 10000ULL);
            uint64_t delayUs;

            result = model.Submit(1, 100, nowUs);
            VerifyOrQuit(result.mAccepted);
            VerifyOrQuit(result.mDeliverAtUs >= nowUs);

            delayUs = result.mDeliverAtUs - nowUs;
            VerifyOrQuit(delayUs <= (params.mLatencyUs + params.mJitterUs));

            if (delayUs == 0)
            {
                sawZeroDelay = true;
            }
            else if (delayUs > params.mLatencyUs)
            {
                sawPositiveDelay = true;
            }
        }

        VerifyOrQuit(sawZeroDelay);
        VerifyOrQuit(sawPositiveDelay);
    }

    model.Reset();
    params             = InfraIfLinkParams{};
    params.mEnabled    = true;
    params.mLatencyUs  = 10000;
    params.mBitrateBps = 800000;
    model.SetParams(params);

    result = model.Submit(1, 100, NumericLimits<uint64_t>::kMax - 500);
    VerifyOrQuit(result.mAccepted);
    VerifyOrQuit(result.mTxEndUs == NumericLimits<uint64_t>::kMax);
    VerifyOrQuit(result.mDeliverAtUs == NumericLimits<uint64_t>::kMax);
}

static void TestDisabledDefault(void)
{
    Core             nexus;
    Node            &nodeA = nexus.CreateNode();
    Node            &nodeB = nexus.CreateNode();
    EchoReplyTracker tracker;

    Log("---------------------------------------------------------------------------------------");
    Log("TestDisabledDefault");

    VerifyOrQuit(!nexus.GetInfraIfLinkModel().IsEnabled());

    nodeA.mInfraIf.SetEchoReplyHandler(EchoReplyTracker::HandleReply, &tracker);
    nodeA.mInfraIf.SendEchoRequest(nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), kEchoId,
                                   16);
    nexus.AdvanceTime(0);

    VerifyOrQuit(tracker.mCount == 1);
    VerifyOrQuit(tracker.mLastId == kEchoId);
    VerifyOrQuit(tracker.mLastReplyUs == 0);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 0);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);
}

static void TestPropagationDelay(void)
{
    static constexpr uint64_t kOneWayLatencyUs = 25000;

    Core              nexus;
    Node             &nodeA = nexus.CreateNode();
    Node             &nodeB = nexus.CreateNode();
    InfraIfLinkParams params;
    EchoReplyTracker  tracker;
    uint64_t          sendTimeUs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestPropagationDelay");

    params.mEnabled   = true;
    params.mLatencyUs = kOneWayLatencyUs;
    nexus.SetInfraIfLinkParams(params);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().IsEnabled());

    nodeA.mInfraIf.SetEchoReplyHandler(EchoReplyTracker::HandleReply, &tracker);

    sendTimeUs = nexus.GetNowMicro64();
    nodeA.mInfraIf.SendEchoRequest(nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), kEchoId,
                                   16);

    nexus.AdvanceTime(49);
    VerifyOrQuit(tracker.mCount == 0);

    nexus.AdvanceTime(1);
    VerifyOrQuit(tracker.mCount == 1);
    VerifyOrQuit(tracker.mLastId == kEchoId);
    VerifyOrQuit((tracker.mLastReplyUs - sendTimeUs) == (2 * kOneWayLatencyUs));

    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 2);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 2);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedLoss == 0);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedQueueFull == 0);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);

    sendTimeUs = nexus.GetNowMicro64();
    nodeA.mInfraIf.SendEchoRequest(nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(),
                                   kEchoId + 1, 16);
    nexus.AdvanceTime(10);
    VerifyOrQuit(tracker.mCount == 1);

    params.mEnabled = false;
    nexus.SetInfraIfLinkParams(params);

    nexus.AdvanceTime(20);
    VerifyOrQuit(tracker.mCount == 2);
    VerifyOrQuit(tracker.mLastId == (kEchoId + 1));
    VerifyOrQuit((tracker.mLastReplyUs - sendTimeUs) == kOneWayLatencyUs);
}

static void TestJitterFifoAndReorder(void)
{
    static constexpr uint64_t kSeed       = 12345;
    static constexpr uint32_t kNumPackets = 30;
    static constexpr uint64_t kLatencyUs  = 20000;
    static constexpr uint64_t kJitterUs   = 15000;
    static constexpr uint16_t kPacketSize = 100;

    Core              nexus;
    InfraIfLinkParams params;

    Log("---------------------------------------------------------------------------------------");
    Log("TestJitterFifoAndReorder");

    {
        Node                 &nodeA = nexus.CreateNode();
        Node                 &nodeB = nexus.CreateNode();
        UdpCaptureContext     captureB;
        std::vector<uint64_t> sendTimes;
        bool                  delayVaried = false;
        uint64_t              firstDelay  = 0;

        captureB.mTargetNodeId = nodeB.GetId();
        sUdpCaptureA           = nullptr;
        sUdpCaptureB           = &captureB;
        nodeB.mInfraIf.SetUdpHook(HandleTestUdpHook);

        nexus.SetRandomSeed(kSeed);
        params               = InfraIfLinkParams{};
        params.mEnabled      = true;
        params.mLatencyUs    = kLatencyUs;
        params.mJitterUs     = kJitterUs;
        params.mAllowReorder = false;
        nexus.SetInfraIfLinkParams(params);

        for (uint32_t i = 0; i < kNumPackets; i++)
        {
            sendTimes.push_back(nexus.GetNowMicro64());
            SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), i,
                       kPacketSize);
            nexus.AdvanceTime(2);
        }

        nexus.AdvanceTime(100);
        sUdpCaptureB = nullptr;

        VerifyOrQuit(captureB.mArrivals.size() == kNumPackets);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mReorderedPackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == kNumPackets);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == kNumPackets);

        for (uint32_t i = 0; i < kNumPackets; i++)
        {
            uint64_t delayUs = captureB.mArrivals[i].mTimeUs - sendTimes[i];

            VerifyOrQuit(captureB.mArrivals[i].mSeq == i);
            VerifyOrQuit(delayUs >= (kLatencyUs - kJitterUs));

            if (i > 0)
            {
                VerifyOrQuit(captureB.mArrivals[i].mTimeUs >= captureB.mArrivals[i - 1].mTimeUs);
                if (delayUs != firstDelay)
                {
                    delayVaried = true;
                }
            }
            else
            {
                firstDelay = delayUs;
            }
        }

        VerifyOrQuit(delayVaried);
    }

    {
        std::vector<UdpArrival> run1;
        std::vector<UdpArrival> run2;
        uint64_t                reorderedRun1 = 0;
        uint64_t                reorderedRun2 = 0;

        for (uint8_t run = 0; run < 2; run++)
        {
            nexus.Reset();
            nexus.SetRandomSeed(kSeed);

            params               = InfraIfLinkParams{};
            params.mEnabled      = true;
            params.mLatencyUs    = kLatencyUs;
            params.mJitterUs     = kJitterUs;
            params.mAllowReorder = true;
            nexus.SetInfraIfLinkParams(params);

            {
                Node             &nodeA = nexus.CreateNode();
                Node             &nodeB = nexus.CreateNode();
                UdpCaptureContext captureB;

                captureB.mTargetNodeId = nodeB.GetId();
                sUdpCaptureA           = nullptr;
                sUdpCaptureB           = &captureB;
                nodeB.mInfraIf.SetUdpHook(HandleTestUdpHook);

                for (uint32_t i = 0; i < kNumPackets; i++)
                {
                    SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), i,
                               kPacketSize);
                }

                nexus.AdvanceTime(100);
                sUdpCaptureB = nullptr;

                VerifyOrQuit(captureB.mArrivals.size() == kNumPackets);

                if (run == 0)
                {
                    run1          = captureB.mArrivals;
                    reorderedRun1 = nexus.GetInfraIfLinkModel().GetStats().mReorderedPackets;
                }
                else
                {
                    run2          = captureB.mArrivals;
                    reorderedRun2 = nexus.GetInfraIfLinkModel().GetStats().mReorderedPackets;
                }
            }
        }

        VerifyOrQuit(reorderedRun1 > 0);
        VerifyOrQuit(reorderedRun1 == reorderedRun2);
        VerifyOrQuit(run1 == run2);

        {
            bool     sawOutOfOrder = false;
            uint32_t maxSeqSeen    = 0;

            for (size_t i = 0; i < run1.size(); i++)
            {
                if ((i > 0) && (run1[i].mSeq < maxSeqSeen))
                {
                    sawOutOfOrder = true;
                }

                maxSeqSeen = Max(maxSeqSeen, run1[i].mSeq);
            }

            VerifyOrQuit(sawOutOfOrder);
        }
    }
}

static void TestBitrateQueueTailDropAndFullDuplex(void)
{
    static constexpr uint64_t kBitrateBps    = 800000;
    static constexpr uint64_t kLatencyUs     = 50000;
    static constexpr uint16_t kPacketSize    = 100;
    static constexpr uint64_t kExpectedTxUs  = 1000;
    static constexpr uint32_t kMaxQueuePkts  = 4;
    static constexpr uint32_t kMaxQueueBytes = 250;

    Core nexus;

    Log("---------------------------------------------------------------------------------------");
    Log("TestBitrateQueueTailDropAndFullDuplex");

    {
        Node             &nodeA = nexus.CreateNode();
        Node             &nodeB = nexus.CreateNode();
        UdpCaptureContext captureB;
        InfraIfLinkParams params;
        uint64_t          t0;

        captureB.mTargetNodeId = nodeB.GetId();
        sUdpCaptureA           = nullptr;
        sUdpCaptureB           = &captureB;
        nodeB.mInfraIf.SetUdpHook(HandleTestUdpHook);

        params.mEnabled         = true;
        params.mLatencyUs       = kLatencyUs;
        params.mBitrateBps      = kBitrateBps;
        params.mMaxQueuePackets = kMaxQueuePkts;
        nexus.SetInfraIfLinkParams(params);

        t0 = nexus.GetNowMicro64();
        for (uint32_t i = 0; i < 6; i++)
        {
            SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), i,
                       kPacketSize);
        }

        nexus.AdvanceTime(0);

        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 6);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedQueueFull == 2);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 4);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 400);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mPeakQueuePackets == 4);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mPeakQueueBytes == 400);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);

        nexus.AdvanceTime(2);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 2);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 200);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);

        nexus.AdvanceTime(2);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);

        SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), 10, kPacketSize);
        SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), 11, kPacketSize);

        nexus.AdvanceTime(100);
        sUdpCaptureB = nullptr;

        VerifyOrQuit(captureB.mArrivals.size() == 6);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 8);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 6);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedQueueFull == 2);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 0);

        for (uint32_t i = 0; i < 4; i++)
        {
            VerifyOrQuit(captureB.mArrivals[i].mSeq == i);
            VerifyOrQuit(captureB.mArrivals[i].mTimeUs == (t0 + ((i + 1) * kExpectedTxUs) + kLatencyUs));
        }

        VerifyOrQuit(captureB.mArrivals[4].mSeq == 10);
        VerifyOrQuit(captureB.mArrivals[4].mTimeUs == (t0 + (5 * kExpectedTxUs) + kLatencyUs));
        VerifyOrQuit(captureB.mArrivals[5].mSeq == 11);
        VerifyOrQuit(captureB.mArrivals[5].mTimeUs == (t0 + (6 * kExpectedTxUs) + kLatencyUs));
    }

    {
        nexus.Reset();

        {
            Node             &nodeA = nexus.CreateNode();
            Node             &nodeB = nexus.CreateNode();
            UdpCaptureContext captureB;
            InfraIfLinkParams params;

            captureB.mTargetNodeId = nodeB.GetId();
            sUdpCaptureA           = nullptr;
            sUdpCaptureB           = &captureB;
            nodeB.mInfraIf.SetUdpHook(HandleTestUdpHook);

            params.mEnabled       = true;
            params.mLatencyUs     = 10000;
            params.mBitrateBps    = kBitrateBps;
            params.mMaxQueueBytes = kMaxQueueBytes;
            nexus.SetInfraIfLinkParams(params);

            for (uint32_t i = 0; i < 4; i++)
            {
                SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), i,
                           kPacketSize);
            }

            nexus.AdvanceTime(0);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 2);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 200);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mPeakQueueBytes == 200);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedQueueFull == 2);

            nexus.AdvanceTime(50);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 0);
            VerifyOrQuit(captureB.mArrivals.size() == 2);

            SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), 99, 300);
            nexus.AdvanceTime(50);
            sUdpCaptureB = nullptr;

            VerifyOrQuit(captureB.mArrivals.size() == 2);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedQueueFull == 3);
        }
    }

    {
        nexus.Reset();

        {
            Node             &nodeA = nexus.CreateNode();
            Node             &nodeB = nexus.CreateNode();
            UdpCaptureContext captureA;
            UdpCaptureContext captureB;
            InfraIfLinkParams params;
            uint64_t          t0;

            captureA.mTargetNodeId = nodeA.GetId();
            captureB.mTargetNodeId = nodeB.GetId();
            sUdpCaptureA           = &captureA;
            sUdpCaptureB           = &captureB;
            nodeA.mInfraIf.SetUdpHook(HandleTestUdpHook);
            nodeB.mInfraIf.SetUdpHook(HandleTestUdpHook);

            params.mEnabled         = true;
            params.mLatencyUs       = 10000;
            params.mBitrateBps      = kBitrateBps;
            params.mMaxQueuePackets = 2;
            nexus.SetInfraIfLinkParams(params);

            t0 = nexus.GetNowMicro64();

            for (uint32_t i = 0; i < 5; i++)
            {
                SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), i,
                           kPacketSize);
            }

            for (uint32_t i = 0; i < 2; i++)
            {
                SendSeqUdp(nodeB, nodeB.mInfraIf.GetLinkLocalAddress(), nodeA.mInfraIf.GetLinkLocalAddress(), 100 + i,
                           kPacketSize);
            }

            nexus.AdvanceTime(0);

            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 7);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedQueueFull == 3);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 4);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mPeakQueuePackets == 4);

            nexus.GetInfraIfLinkModel().ResetStats();
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 0);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedQueueFull == 0);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 4);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 400);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mPeakQueuePackets == 4);

            nexus.AdvanceTime(50);
            sUdpCaptureA = nullptr;
            sUdpCaptureB = nullptr;

            VerifyOrQuit(captureB.mArrivals.size() == 2);
            VerifyOrQuit(captureA.mArrivals.size() == 2);
            VerifyOrQuit(captureA.mArrivals[0].mSeq == 100);
            VerifyOrQuit(captureA.mArrivals[0].mTimeUs == (t0 + 11000));
            VerifyOrQuit(captureA.mArrivals[1].mSeq == 101);
            VerifyOrQuit(captureA.mArrivals[1].mTimeUs == (t0 + 12000));
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 0);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 4);
        }
    }
}

static void TestDeterministicLoss(void)
{
    static constexpr uint32_t kNumPackets = 200;
    static constexpr uint16_t kPacketSize = 80;
    static constexpr uint64_t kSeedA      = 42;
    static constexpr uint64_t kSeedB      = 999;

    Core nexus;

    Log("---------------------------------------------------------------------------------------");
    Log("TestDeterministicLoss");

    {
        Node             &nodeA = nexus.CreateNode();
        Node             &nodeB = nexus.CreateNode();
        UdpCaptureContext captureB;
        InfraIfLinkParams params;

        captureB.mTargetNodeId = nodeB.GetId();
        sUdpCaptureA           = nullptr;
        sUdpCaptureB           = &captureB;
        nodeB.mInfraIf.SetUdpHook(HandleTestUdpHook);

        params.mEnabled   = true;
        params.mLatencyUs = 5000;
        params.mLossRate  = 0.0;
        nexus.SetInfraIfLinkParams(params);

        for (uint32_t i = 0; i < 50; i++)
        {
            SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), i,
                       kPacketSize);
        }

        nexus.AdvanceTime(20);
        VerifyOrQuit(captureB.mArrivals.size() == 50);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedLoss == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 50);

        captureB.mArrivals.clear();
        nexus.GetInfraIfLinkModel().ResetStats();

        params.mLossRate = 1.0;
        nexus.SetInfraIfLinkParams(params);

        for (uint32_t i = 0; i < 50; i++)
        {
            SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), i,
                       kPacketSize);
        }

        nexus.AdvanceTime(20);
        sUdpCaptureB = nullptr;

        VerifyOrQuit(captureB.mArrivals.empty());
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 50);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedLoss == 50);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);
    }

    {
        std::vector<UdpArrival> runA1;
        std::vector<UdpArrival> runA2;
        std::vector<UdpArrival> runB;
        uint64_t                droppedA1 = 0;
        uint64_t                droppedA2 = 0;

        for (uint8_t idx = 0; idx < 3; idx++)
        {
            uint64_t          seed = (idx < 2) ? kSeedA : kSeedB;
            InfraIfLinkParams params;

            nexus.Reset();
            nexus.SetRandomSeed(seed);

            params.mEnabled   = true;
            params.mLatencyUs = 5000;
            params.mLossRate  = 0.25;
            nexus.SetInfraIfLinkParams(params);

            {
                Node             &nodeA = nexus.CreateNode();
                Node             &nodeB = nexus.CreateNode();
                UdpCaptureContext captureB;

                captureB.mTargetNodeId = nodeB.GetId();
                sUdpCaptureA           = nullptr;
                sUdpCaptureB           = &captureB;
                nodeB.mInfraIf.SetUdpHook(HandleTestUdpHook);

                for (uint32_t i = 0; i < kNumPackets; i++)
                {
                    SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), i,
                               kPacketSize);
                }

                nexus.AdvanceTime(20);
                sUdpCaptureB = nullptr;

                VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == kNumPackets);
                VerifyOrQuit((nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets +
                              nexus.GetInfraIfLinkModel().GetStats().mDroppedLoss) == kNumPackets);
                VerifyOrQuit(captureB.mArrivals.size() == nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets);

                if (idx == 0)
                {
                    runA1     = captureB.mArrivals;
                    droppedA1 = nexus.GetInfraIfLinkModel().GetStats().mDroppedLoss;
                }
                else if (idx == 1)
                {
                    runA2     = captureB.mArrivals;
                    droppedA2 = nexus.GetInfraIfLinkModel().GetStats().mDroppedLoss;
                }
                else
                {
                    runB = captureB.mArrivals;
                }
            }
        }

        VerifyOrQuit((droppedA1 >= 25) && (droppedA1 <= 75));
        VerifyOrQuit(droppedA1 == droppedA2);
        VerifyOrQuit(runA1 == runA2);
        VerifyOrQuit(!(runA1 == runB));
    }
}

static void TestBypassLinkLocal(void)
{
    static constexpr uint64_t kLatencyUs = 50000;

    Core              nexus;
    Node             &nodeA = nexus.CreateNode();
    Node             &nodeB = nexus.CreateNode();
    InfraIfLinkParams params;
    Ip6::Address      addrA;
    Ip6::Address      addrB;
    Ip6::Prefix       raPrefix;
    EchoReplyTracker  tracker;
    uint64_t          sendTimeUs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestBypassLinkLocal");

    SuccessOrQuit(addrA.FromString("2001:db8:1::1"));
    SuccessOrQuit(addrB.FromString("2001:db8:1::2"));
    SuccessOrQuit(raPrefix.FromString("2001:db8:99::/64"));

    nodeA.mInfraIf.AddAddress(addrA);
    nodeB.mInfraIf.AddAddress(addrB);
    nodeA.mInfraIf.SetEchoReplyHandler(EchoReplyTracker::HandleReply, &tracker);

    params.mEnabled         = true;
    params.mLatencyUs       = kLatencyUs;
    params.mLossRate        = 1.0;
    params.mBypassLinkLocal = true;
    nexus.SetInfraIfLinkParams(params);

    nodeA.mInfraIf.SendRouterAdvertisement(Ip6::Address::GetLinkLocalAllNodesMulticast(), &raPrefix, nullptr);
    nexus.AdvanceTime(0);
    VerifyOrQuit(nodeB.mInfraIf.FindAddress(raPrefix) != nullptr);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 0);

    sendTimeUs = nexus.GetNowMicro64();
    nodeA.mInfraIf.SendEchoRequest(nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), kEchoId,
                                   16);
    nexus.AdvanceTime(0);
    VerifyOrQuit(tracker.mCount == 1);
    VerifyOrQuit(tracker.mLastReplyUs == sendTimeUs);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 0);

    nodeA.mInfraIf.SendEchoRequest(addrA, addrB, kEchoId + 1, 16);
    nexus.AdvanceTime(200);
    VerifyOrQuit(tracker.mCount == 1);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 1);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedLoss == 1);

    params.mLossRate = 0.0;
    nexus.SetInfraIfLinkParams(params);
    nexus.GetInfraIfLinkModel().ResetStats();

    sendTimeUs = nexus.GetNowMicro64();
    nodeA.mInfraIf.SendEchoRequest(addrA, addrB, kEchoId + 2, 16);
    nexus.AdvanceTime(200);
    VerifyOrQuit(tracker.mCount == 2);
    VerifyOrQuit((tracker.mLastReplyUs - sendTimeUs) == (2 * kLatencyUs));

    sendTimeUs = nexus.GetNowMicro64();
    nodeA.mInfraIf.SendEchoRequest(nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(),
                                   kEchoId + 3, 16);
    nexus.AdvanceTime(0);
    VerifyOrQuit(tracker.mCount == 3);
    VerifyOrQuit(tracker.mLastReplyUs == sendTimeUs);

    params.mBypassLinkLocal = false;
    nexus.SetInfraIfLinkParams(params);

    sendTimeUs = nexus.GetNowMicro64();
    nodeA.mInfraIf.SendEchoRequest(nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(),
                                   kEchoId + 4, 16);
    nexus.AdvanceTime(200);
    VerifyOrQuit(tracker.mCount == 4);
    VerifyOrQuit((tracker.mLastReplyUs - sendTimeUs) == (2 * kLatencyUs));
}

static void TestEndToEndThreadBrWanTcpAndEcho(void)
{
    static constexpr uint64_t kWanLatencyUs = 25000;
    static constexpr uint64_t kWanBitrate   = 2000000;
    static constexpr uint16_t kEchoPayload  = 32;
    static const char         kClientMsg[]  = "hello-wan-over-thread";
    static const char         kServerMsg[]  = "ack-from-wan-host";

    Core              nexus;
    Node             &br1     = nexus.CreateNode();
    Node             &ed1     = nexus.CreateNode();
    Node             &ethHost = nexus.CreateNode();
    Node             &wanHost = nexus.CreateNode();
    InfraIfLinkParams params;
    Ip6::Prefix       br1OmrPrefix;
    Ip6::Prefix       br1OnLinkPrefix;
    Ip6::Prefix       wanOmrPrefix;

    Log("---------------------------------------------------------------------------------------");
    Log("TestEndToEndThreadBrWanTcpAndEcho");

    br1.SetName("BR_1");
    ed1.SetName("ED_1");
    ethHost.SetName("ETH_HOST");
    wanHost.SetName("WAN_HOST");

    AllowLinkBetween(br1, ed1);

    EnableTrelMdnsIfNeeded(br1);
    EnableTrelMdnsIfNeeded(ed1);
    EnableTrelMdnsIfNeeded(wanHost);

    nexus.AdvanceTime(0);

    br1.Form();
    wanHost.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(br1.Get<Mle::Mle>().IsLeader());
    VerifyOrQuit(wanHost.Get<Mle::Mle>().IsLeader());

    br1.Get<BorderRouter::InfraIf>().Init(kInfraIfIndex, true);
    br1.Get<BorderRouter::RoutingManager>().Init();
    SuccessOrQuit(br1.Get<BorderRouter::RoutingManager>().SetEnabled(true));

    wanHost.Get<BorderRouter::InfraIf>().Init(kInfraIfIndex, true);
    wanHost.Get<BorderRouter::RoutingManager>().Init();
    SuccessOrQuit(wanHost.Get<BorderRouter::RoutingManager>().SetEnabled(true));

    ed1.Join(br1, Node::kAsFed);
    nexus.AdvanceTime(kAttachAsFedTime);
    VerifyOrQuit(ed1.Get<Mle::Mle>().IsChild());

    nexus.AdvanceTime(kBrActionTime);

    SuccessOrQuit(br1.Get<BorderRouter::RoutingManager>().GetOmrPrefix(br1OmrPrefix));
    SuccessOrQuit(br1.Get<BorderRouter::RoutingManager>().GetFavoredOnLinkPrefix(br1OnLinkPrefix));
    SuccessOrQuit(wanHost.Get<BorderRouter::RoutingManager>().GetOmrPrefix(wanOmrPrefix));

    {
        const Ip6::Address &ed1Omr     = ed1.FindMatchingAddress(br1OmrPrefix.ToString().AsCString());
        const Ip6::Address &ethHostUla = ethHost.mInfraIf.FindMatchingAddress(br1OnLinkPrefix.ToString().AsCString());
        const Ip6::Address &wanHostOmr = wanHost.FindMatchingAddress(wanOmrPrefix.ToString().AsCString());

        params.mEnabled         = true;
        params.mLatencyUs       = kWanLatencyUs;
        params.mBitrateBps      = kWanBitrate;
        params.mBypassLinkLocal = true;
        nexus.SetInfraIfLinkParams(params);
        nexus.GetInfraIfLinkModel().ResetStats();

        {
            static constexpr uint32_t kEchoIp6Len    = sizeof(Ip6::Header) + sizeof(Ip6::Icmp6Header) + kEchoPayload;
            static constexpr uint64_t kMaxRadioRttUs = 25000;
            uint64_t                  expectedWanRtt =
                2 * (kWanLatencyUs + InfraIfLinkModel::CalcTxDurationUs(kEchoIp6Len, kWanBitrate));
            ThreadIcmpTracker  icmpTracker;
            Ip6::Icmp::Handler icmpHandler(ThreadIcmpTracker::HandleIcmp, &icmpTracker);
            uint64_t           sendTimeUs;
            uint64_t           rttUs;

            icmpTracker.mExpectedId = kEchoId;
            SuccessOrQuit(ed1.Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

            sendTimeUs = nexus.GetNowMicro64();
            ed1.SendEchoRequest(ethHostUla, kEchoId, kEchoPayload, 64, &ed1Omr);
            nexus.AdvanceTime(200);

            SuccessOrQuit(ed1.Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));

            VerifyOrQuit(icmpTracker.mCount >= 1);
            rttUs = icmpTracker.mLastReplyUs - sendTimeUs;
            VerifyOrQuit((rttUs >= expectedWanRtt) && (rttUs <= (expectedWanRtt + kMaxRadioRttUs)));
        }

        {
            TcpEndpointContext serverCtx;
            TcpEndpointContext clientCtx;
            TcpListenerContext listenerCtx;
            Ip6::SockAddr      listenSockAddr;
            Ip6::SockAddr      serverSockAddr;
            otLinkedBuffer     clientSendBuf;
            otLinkedBuffer     serverSendBuf;
            uint64_t           connectStartUs;

            serverCtx.Initialize(wanHost);
            listenerCtx.Initialize(wanHost, serverCtx);

            listenSockAddr.Clear();
            listenSockAddr.SetPort(kTestTcpPort);
            SuccessOrQuit(listenerCtx.mListener.Listen(listenSockAddr));

            clientCtx.Initialize(ed1);

            serverSockAddr.Clear();
            serverSockAddr.SetAddress(wanHostOmr);
            serverSockAddr.SetPort(kTestTcpPort);

            connectStartUs = nexus.GetNowMicro64();
            SuccessOrQuit(clientCtx.mEndpoint.Connect(serverSockAddr, OT_TCP_CONNECT_NO_FAST_OPEN));

            nexus.AdvanceTime(40);
            VerifyOrQuit(!clientCtx.mEstablished);

            nexus.AdvanceTime(500);
            VerifyOrQuit(listenerCtx.mAcceptDone);
            VerifyOrQuit(serverCtx.mEstablished);
            VerifyOrQuit(clientCtx.mEstablished);
            VerifyOrQuit(!serverCtx.mDisconnected);
            VerifyOrQuit(!clientCtx.mDisconnected);
            VerifyOrQuit((clientCtx.mEstablishedUs - connectStartUs) >= (2 * kWanLatencyUs));

            ClearAllBytes(clientSendBuf);
            clientSendBuf.mData   = reinterpret_cast<const uint8_t *>(kClientMsg);
            clientSendBuf.mLength = sizeof(kClientMsg) - 1;
            SuccessOrQuit(clientCtx.mEndpoint.SendByReference(clientSendBuf, 0));

            ClearAllBytes(serverSendBuf);
            serverSendBuf.mData   = reinterpret_cast<const uint8_t *>(kServerMsg);
            serverSendBuf.mLength = sizeof(kServerMsg) - 1;
            SuccessOrQuit(serverCtx.mEndpoint.SendByReference(serverSendBuf, 0));

            nexus.AdvanceTime(500);

            VerifyOrQuit(clientCtx.mSendDone);
            VerifyOrQuit(serverCtx.mSendDone);
            VerifyOrQuit(serverCtx.mReceivedData.size() == (sizeof(kClientMsg) - 1));
            VerifyOrQuit(memcmp(serverCtx.mReceivedData.data(), kClientMsg, sizeof(kClientMsg) - 1) == 0);
            VerifyOrQuit(clientCtx.mReceivedData.size() == (sizeof(kServerMsg) - 1));
            VerifyOrQuit(memcmp(clientCtx.mReceivedData.data(), kServerMsg, sizeof(kServerMsg) - 1) == 0);

            SuccessOrQuit(clientCtx.mEndpoint.Deinitialize());
            SuccessOrQuit(serverCtx.mEndpoint.Deinitialize());
            SuccessOrQuit(listenerCtx.mListener.Deinitialize());
        }

        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets > 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets > 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 0);
    }
}

static void TestEcnThresholdsUnit(void)
{
    static constexpr uint64_t kBitrateBps = 800000;
    static constexpr uint32_t kPacketSize = 100;

    InfraIfLinkModel               model(42);
    InfraIfLinkParams              params;
    InfraIfLinkModel::SubmitResult result;

    Log("---------------------------------------------------------------------------------------");
    Log("TestEcnThresholdsUnit");

    params.mEnabled    = true;
    params.mBitrateBps = kBitrateBps;
    model.SetParams(params);

    for (uint32_t i = 0; i < 5; i++)
    {
        result = model.Submit(1, kPacketSize, 0);
        VerifyOrQuit(result.mAccepted);
        VerifyOrQuit(!result.mMarkEcnCe);
    }

    VerifyOrQuit(model.GetStats().mEcnMarkedPackets == 0);

    model.Reset();
    params                      = InfraIfLinkParams{};
    params.mEnabled             = true;
    params.mBitrateBps          = 0;
    params.mEcnThresholdPackets = 1;
    params.mEcnThresholdBytes   = 1;
    params.mEcnThresholdDelayUs = 1;
    model.SetParams(params);

    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted);
    VerifyOrQuit(!result.mMarkEcnCe);

    model.Reset();
    params                      = InfraIfLinkParams{};
    params.mEnabled             = true;
    params.mBitrateBps          = kBitrateBps;
    params.mMaxQueuePackets     = 4;
    params.mEcnThresholdPackets = 3;
    model.SetParams(params);

    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && !result.mMarkEcnCe);
    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && !result.mMarkEcnCe);
    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && result.mMarkEcnCe);
    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && result.mMarkEcnCe);
    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(!result.mAccepted && (result.mDropReason == InfraIfLinkModel::kDropQueueFull) && !result.mMarkEcnCe);

    result = model.Submit(1, kPacketSize, 2000);
    VerifyOrQuit(result.mAccepted && result.mMarkEcnCe);

    result = model.Submit(1, kPacketSize, 10000);
    VerifyOrQuit(result.mAccepted && !result.mMarkEcnCe);

    model.Reset();
    params                    = InfraIfLinkParams{};
    params.mEnabled           = true;
    params.mBitrateBps        = kBitrateBps;
    params.mEcnThresholdBytes = 250;
    model.SetParams(params);

    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && !result.mMarkEcnCe);
    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && !result.mMarkEcnCe);
    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && result.mMarkEcnCe);

    model.Reset();
    params                    = InfraIfLinkParams{};
    params.mEnabled           = true;
    params.mBitrateBps        = kBitrateBps;
    params.mEcnThresholdBytes = 200;
    model.SetParams(params);

    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && !result.mMarkEcnCe);
    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && result.mMarkEcnCe);

    model.Reset();
    params                      = InfraIfLinkParams{};
    params.mEnabled             = true;
    params.mBitrateBps          = kBitrateBps;
    params.mEcnThresholdDelayUs = 2000;
    model.SetParams(params);

    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && !result.mMarkEcnCe);
    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && !result.mMarkEcnCe);
    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && result.mMarkEcnCe);
    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(result.mAccepted && result.mMarkEcnCe);

    model.Reset();
    params                      = InfraIfLinkParams{};
    params.mEnabled             = true;
    params.mBitrateBps          = 256000;
    params.mEcnThresholdDelayUs = 5000;
    model.SetParams(params);

    result = model.Submit(1, 1280, 0);
    VerifyOrQuit(result.mAccepted && !result.mMarkEcnCe);
    VerifyOrQuit(result.mTxEndUs == 40000);
    result = model.Submit(1, 1280, 0);
    VerifyOrQuit(result.mAccepted && result.mMarkEcnCe);
    VerifyOrQuit(result.mTxEndUs == 80000);

    model.Reset();
    params                      = InfraIfLinkParams{};
    params.mEnabled             = true;
    params.mBitrateBps          = kBitrateBps;
    params.mEcnThresholdPackets = 1;
    params.mLossRate            = 1.0;
    model.SetParams(params);

    result = model.Submit(1, kPacketSize, 0);
    VerifyOrQuit(!result.mAccepted && (result.mDropReason == InfraIfLinkModel::kDropLoss) && !result.mMarkEcnCe);

    model.RecordEcnMarked();
    model.RecordEcnMarked();
    VerifyOrQuit(model.GetStats().mEcnMarkedPackets == 2);
    model.ResetStats();
    VerifyOrQuit(model.GetStats().mEcnMarkedPackets == 0);
}

static void TestPerNodeParamsUnit(void)
{
    static constexpr uint32_t kNodeA       = 1;
    static constexpr uint32_t kNodeB       = 2;
    static constexpr uint32_t kNodeC       = 3;
    static constexpr uint32_t kPacketBytes = 1280;

    InfraIfLinkModel               model(42);
    InfraIfLinkParams              paramsA;
    InfraIfLinkParams              paramsB;
    InfraIfLinkParams              globalParams;
    InfraIfLinkModel::SubmitResult result;

    Log("---------------------------------------------------------------------------------------");
    Log("TestPerNodeParamsUnit");

    VerifyOrQuit(!model.IsEnabled());
    VerifyOrQuit(!model.IsEnabledFor(kNodeA));
    VerifyOrQuit(!model.HasNodeParams(kNodeA));

    paramsA.mEnabled    = true;
    paramsA.mLatencyUs  = 10000;
    paramsA.mBitrateBps = 100000000;
    paramsA.mLossRate   = 2.5;
    model.SetNodeParams(kNodeA, paramsA);
    VerifyOrQuit(model.GetEffectiveParams(kNodeA).mLossRate == 1.0);

    paramsA.mLossRate = std::numeric_limits<double>::quiet_NaN();
    model.SetNodeParams(kNodeA, paramsA);
    VerifyOrQuit(model.GetEffectiveParams(kNodeA).mLossRate == 0.0);

    VerifyOrQuit(model.IsEnabled());
    VerifyOrQuit(model.IsEnabledFor(kNodeA));
    VerifyOrQuit(!model.IsEnabledFor(kNodeB));
    VerifyOrQuit(model.HasNodeParams(kNodeA));
    VerifyOrQuit(!model.HasNodeParams(kNodeB));

    paramsB.mEnabled    = true;
    paramsB.mLatencyUs  = 80000;
    paramsB.mBitrateBps = 256000;
    model.SetNodeParams(kNodeB, paramsB);

    VerifyOrQuit(model.IsEnabledFor(kNodeB));
    VerifyOrQuit(!model.IsEnabledFor(kNodeC));

    result = model.Submit(kNodeA, kPacketBytes, 0);
    VerifyOrQuit(result.mAccepted);
    VerifyOrQuit(result.mTxEndUs == InfraIfLinkModel::CalcTxDurationUs(kPacketBytes, paramsA.mBitrateBps));
    VerifyOrQuit(result.mDeliverAtUs == (result.mTxEndUs + paramsA.mLatencyUs));

    result = model.Submit(kNodeB, kPacketBytes, 0);
    VerifyOrQuit(result.mAccepted);
    VerifyOrQuit(result.mTxEndUs == 40000);
    VerifyOrQuit(result.mDeliverAtUs == 120000);

    result = model.Submit(kNodeC, kPacketBytes, 0);
    VerifyOrQuit(result.mAccepted);
    VerifyOrQuit(result.mTxEndUs == 0);
    VerifyOrQuit(result.mDeliverAtUs == 0);
    VerifyOrQuit(model.GetStats().mSubmittedPackets == 2);

    model.AdvanceTime(200000);

    globalParams.mEnabled   = true;
    globalParams.mLatencyUs = 50000;
    model.SetParams(globalParams);

    {
        InfraIfLinkParams disabledParams;

        disabledParams.mEnabled = false;
        model.SetNodeParams(kNodeB, disabledParams);
    }

    VerifyOrQuit(model.IsEnabled());
    VerifyOrQuit(model.IsEnabledFor(kNodeA));
    VerifyOrQuit(!model.IsEnabledFor(kNodeB));
    VerifyOrQuit(model.IsEnabledFor(kNodeC));
    VerifyOrQuit(model.GetEffectiveParams(kNodeC).mLatencyUs == 50000);

    result = model.Submit(kNodeB, 100, 200000);
    VerifyOrQuit(result.mAccepted && (result.mDeliverAtUs == 200000));

    result = model.Submit(kNodeC, 100, 200000);
    VerifyOrQuit(result.mAccepted && (result.mDeliverAtUs == 250000));

    {
        InfraIfLinkParams longLatency;
        InfraIfLinkParams disabledParams;
        InfraIfLinkParams shortLatency;

        model.Reset();
        model.SetParams(InfraIfLinkParams{});

        longLatency.mEnabled      = true;
        longLatency.mLatencyUs    = 100000;
        longLatency.mAllowReorder = false;
        model.SetNodeParams(kNodeA, longLatency);

        result = model.Submit(kNodeA, 100, 0);
        VerifyOrQuit(result.mDeliverAtUs == 100000);

        disabledParams.mEnabled = false;
        model.SetNodeParams(kNodeA, disabledParams);
        VerifyOrQuit(!model.IsEnabled());

        shortLatency.mEnabled      = true;
        shortLatency.mLatencyUs    = 1000;
        shortLatency.mAllowReorder = false;
        model.SetNodeParams(kNodeA, shortLatency);

        result = model.Submit(kNodeA, 100, 1000);
        VerifyOrQuit(result.mDeliverAtUs == 2000);
    }

    {
        InfraIfLinkParams slowGlobal;
        InfraIfLinkParams fastGlobal;
        InfraIfLinkParams disabledNode;

        model.Reset();
        slowGlobal.mEnabled      = true;
        slowGlobal.mLatencyUs    = 100000;
        slowGlobal.mAllowReorder = false;
        model.SetParams(slowGlobal);

        result = model.Submit(kNodeB, 100, 0);
        VerifyOrQuit(result.mDeliverAtUs == 100000);

        disabledNode.mEnabled = false;
        model.SetNodeParams(kNodeB, disabledNode);

        fastGlobal.mEnabled      = true;
        fastGlobal.mLatencyUs    = 1000;
        fastGlobal.mAllowReorder = false;
        model.SetParams(fastGlobal);

        model.ClearNodeParams(kNodeB);
        VerifyOrQuit(!model.HasNodeParams(kNodeB));
        VerifyOrQuit(model.IsEnabledFor(kNodeB));

        result = model.Submit(kNodeB, 100, 1000);
        VerifyOrQuit(result.mDeliverAtUs == 2000);
    }

    {
        InfraIfLinkParams queuedParams;

        model.Reset();
        model.SetParams(InfraIfLinkParams{});

        queuedParams.mEnabled    = true;
        queuedParams.mLatencyUs  = 10000;
        queuedParams.mBitrateBps = 800000;
        model.SetNodeParams(kNodeA, queuedParams);
        model.SetNodeParams(kNodeB, queuedParams);

        result = model.Submit(kNodeB, 100, 0);
        VerifyOrQuit(result.mAccepted);
        VerifyOrQuit(model.GetStats().mCurrentQueuePackets == 1);

        model.ClearNodeQueue(kNodeB);
        VerifyOrQuit(model.HasNodeParams(kNodeB));
        VerifyOrQuit(model.IsEnabledFor(kNodeB));
        VerifyOrQuit(model.GetStats().mCurrentQueuePackets == 0);

        result = model.Submit(kNodeB, 100, 0);
        VerifyOrQuit(result.mAccepted);
        VerifyOrQuit(model.GetStats().mCurrentQueuePackets == 1);

        model.RemoveNode(kNodeA);
        VerifyOrQuit(!model.HasNodeParams(kNodeA));
        VerifyOrQuit(model.HasNodeParams(kNodeB));
        VerifyOrQuit(model.IsEnabled());
        VerifyOrQuit(model.GetStats().mCurrentQueuePackets == 1);

        model.RemoveNode(kNodeB);
        VerifyOrQuit(!model.HasNodeParams(kNodeB));
        VerifyOrQuit(!model.IsEnabled());
        VerifyOrQuit(model.GetStats().mCurrentQueuePackets == 0);
    }

    {
        InfraIfLinkParams nodeOverride;

        model.Reset();
        globalParams            = InfraIfLinkParams{};
        globalParams.mEnabled   = true;
        globalParams.mLatencyUs = 20000;
        model.SetParams(globalParams);

        nodeOverride.mEnabled   = true;
        nodeOverride.mLatencyUs = 5000;
        model.SetNodeParams(kNodeA, nodeOverride);
        model.SetNodeParams(kNodeB, nodeOverride);
        result = model.Submit(kNodeA, 100, 0);
        VerifyOrQuit(result.mDeliverAtUs == 5000);
        VerifyOrQuit(model.GetStats().mSubmittedPackets == 1);

        model.ClearAllNodeParams();
        VerifyOrQuit(!model.HasNodeParams(kNodeA));
        VerifyOrQuit(!model.HasNodeParams(kNodeB));
        VerifyOrQuit(model.GetStats().mSubmittedPackets == 1);
        VerifyOrQuit(model.GetEffectiveParams(kNodeA).mLatencyUs == 20000);

        model.SetNodeParams(kNodeA, nodeOverride);
        model.Reset();
        VerifyOrQuit(!model.HasNodeParams(kNodeA));
        VerifyOrQuit(model.IsEnabled());
        VerifyOrQuit(model.GetParams().mLatencyUs == 20000);
        VerifyOrQuit(model.GetStats().mSubmittedPackets == 0);
    }
}

static void TestEcnMarkingEndToEnd(void)
{
    static constexpr uint64_t kBitrateBps = 800000;
    static constexpr uint64_t kLatencyUs  = 10000;
    static constexpr uint16_t kPacketSize = 100;

    Core              nexus;
    Node             &nodeA = nexus.CreateNode();
    Node             &nodeB = nexus.CreateNode();
    Ip6::Address      addrA;
    Ip6::Address      addrB;
    Ip6CaptureContext captureB;
    InfraIfLinkParams params;

    Log("---------------------------------------------------------------------------------------");
    Log("TestEcnMarkingEndToEnd");

    SuccessOrQuit(addrA.FromString("2001:db8:1::1"));
    SuccessOrQuit(addrB.FromString("2001:db8:1::2"));
    nodeA.mInfraIf.AddAddress(addrA);
    nodeB.mInfraIf.AddAddress(addrB);
    nodeB.mInfraIf.SetIp6Hook(Ip6CaptureContext::HandleIp6, &captureB);

    params.mEnabled             = true;
    params.mLatencyUs           = kLatencyUs;
    params.mBitrateBps          = kBitrateBps;
    params.mEcnThresholdPackets = 2;
    params.mBypassLinkLocal     = true;
    nexus.SetNodeInfraIfLinkParams(nodeA.GetId(), params);

    SendSeqUdpWithEcn(nodeA, addrA, addrB, 0, kPacketSize, Ip6::kEcnCapable0, Ip6::kDscpCs2, 0x12345);
    SendSeqUdpWithEcn(nodeA, addrA, addrB, 1, kPacketSize, Ip6::kEcnCapable0, Ip6::kDscpCs2, 0x12345);
    SendSeqUdpWithEcn(nodeA, addrA, addrB, 2, kPacketSize, Ip6::kEcnCapable1, Ip6::kDscpCs4, 0xabcde);
    SendSeqUdpWithEcn(nodeA, addrA, addrB, 3, kPacketSize, Ip6::kEcnNotCapable, Ip6::kDscpCs1, 0x54321);
    SendSeqUdpWithEcn(nodeA, addrA, addrB, 4, kPacketSize, Ip6::kEcnMarked, Ip6::kDscpCs3, 0x0beef);

    nexus.AdvanceTime(50);

    VerifyOrQuit(captureB.mEntries.size() == 5);
    VerifyOrQuit((captureB.mEntries[0].mSeq == 0) && (captureB.mEntries[0].mEcn == Ip6::kEcnCapable0) &&
                 (captureB.mEntries[0].mDscp == Ip6::kDscpCs2) && (captureB.mEntries[0].mFlow == 0x12345));
    VerifyOrQuit((captureB.mEntries[1].mSeq == 1) && (captureB.mEntries[1].mEcn == Ip6::kEcnMarked) &&
                 (captureB.mEntries[1].mDscp == Ip6::kDscpCs2) && (captureB.mEntries[1].mFlow == 0x12345));
    VerifyOrQuit((captureB.mEntries[2].mSeq == 2) && (captureB.mEntries[2].mEcn == Ip6::kEcnMarked) &&
                 (captureB.mEntries[2].mDscp == Ip6::kDscpCs4) && (captureB.mEntries[2].mFlow == 0xabcde));
    VerifyOrQuit((captureB.mEntries[3].mSeq == 3) && (captureB.mEntries[3].mEcn == Ip6::kEcnNotCapable) &&
                 (captureB.mEntries[3].mDscp == Ip6::kDscpCs1) && (captureB.mEntries[3].mFlow == 0x54321));
    VerifyOrQuit((captureB.mEntries[4].mSeq == 4) && (captureB.mEntries[4].mEcn == Ip6::kEcnMarked) &&
                 (captureB.mEntries[4].mDscp == Ip6::kDscpCs3) && (captureB.mEntries[4].mFlow == 0x0beef));

    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 5);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 5);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mEcnMarkedPackets == 2);

    captureB.mEntries.clear();
    nexus.GetInfraIfLinkModel().ResetStats();

    SendSeqUdpWithEcn(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), 50,
                      kPacketSize, Ip6::kEcnCapable0, Ip6::kDscpCs0, 0);
    SendSeqUdpWithEcn(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), 51,
                      kPacketSize, Ip6::kEcnCapable0, Ip6::kDscpCs0, 0);
    nexus.AdvanceTime(0);

    VerifyOrQuit(captureB.mEntries.size() == 2);
    VerifyOrQuit(captureB.mEntries[0].mEcn == Ip6::kEcnCapable0);
    VerifyOrQuit(captureB.mEntries[1].mEcn == Ip6::kEcnCapable0);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 0);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mEcnMarkedPackets == 0);

    captureB.mEntries.clear();
    params.mEcnThresholdPackets = 0;
    params.mEcnThresholdDelayUs = 2000;
    nexus.SetNodeInfraIfLinkParams(nodeA.GetId(), params);

    for (uint32_t i = 0; i < 4; i++)
    {
        SendSeqUdpWithEcn(nodeA, addrA, addrB, 100 + i, kPacketSize, Ip6::kEcnCapable0, Ip6::kDscpCs0, i);
    }

    nexus.AdvanceTime(50);

    VerifyOrQuit(captureB.mEntries.size() == 4);
    VerifyOrQuit(captureB.mEntries[0].mEcn == Ip6::kEcnCapable0);
    VerifyOrQuit(captureB.mEntries[1].mEcn == Ip6::kEcnCapable0);
    VerifyOrQuit(captureB.mEntries[2].mEcn == Ip6::kEcnMarked);
    VerifyOrQuit(captureB.mEntries[3].mEcn == Ip6::kEcnMarked);
    VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mEcnMarkedPackets == 2);

    nodeB.mInfraIf.SetIp6Hook(nullptr, nullptr);
}

static void TestAsymmetricLinkAndEndToEndTcpWithEcn(void)
{
    static constexpr uint64_t kFastLatencyUs = 10000;
    static constexpr uint64_t kFastBitrate   = 100000000;
    static constexpr uint64_t kSlowLatencyUs = 80000;
    static constexpr uint64_t kSlowBitrate   = 256000;
    static constexpr uint16_t kDataPktBytes  = 1280;
    static constexpr uint16_t kEchoPayload   = 64;

    Core nexus;

    Log("---------------------------------------------------------------------------------------");
    Log("TestAsymmetricLinkAndEndToEndTcpWithEcn");

    {
        Node             &nodeA = nexus.CreateNode();
        Node             &nodeB = nexus.CreateNode();
        Node             &nodeC = nexus.CreateNode();
        Ip6::Address      addrA;
        Ip6::Address      addrB;
        Ip6::Address      addrC;
        UdpCaptureContext captureA;
        UdpCaptureContext captureB;
        EchoReplyTracker  tracker;
        InfraIfLinkParams paramsA;
        InfraIfLinkParams paramsB;
        uint64_t          t0;
        uint64_t          expectedAtoB;
        uint64_t          expectedBtoA;
        uint32_t          echoIp6Bytes = sizeof(Ip6::Header) + sizeof(Ip6::Icmp6Header) + kEchoPayload;
        uint64_t          expectedEchoRtt;

        SuccessOrQuit(addrA.FromString("2001:db8:2::1"));
        SuccessOrQuit(addrB.FromString("2001:db8:2::2"));
        SuccessOrQuit(addrC.FromString("2001:db8:2::3"));
        nodeA.mInfraIf.AddAddress(addrA);
        nodeB.mInfraIf.AddAddress(addrB);
        nodeC.mInfraIf.AddAddress(addrC);

        captureA.mTargetNodeId = nodeA.GetId();
        captureB.mTargetNodeId = nodeB.GetId();
        sUdpCaptureA           = &captureA;
        sUdpCaptureB           = &captureB;
        nodeA.mInfraIf.SetUdpHook(HandleTestUdpHook);
        nodeB.mInfraIf.SetUdpHook(HandleTestUdpHook);
        nodeA.mInfraIf.SetEchoReplyHandler(EchoReplyTracker::HandleReply, &tracker);

        paramsA.mEnabled         = true;
        paramsA.mLatencyUs       = kFastLatencyUs;
        paramsA.mBitrateBps      = kFastBitrate;
        paramsA.mBypassLinkLocal = true;
        nexus.SetNodeInfraIfLinkParams(nodeA.GetId(), paramsA);

        paramsB.mEnabled         = true;
        paramsB.mLatencyUs       = kSlowLatencyUs;
        paramsB.mBitrateBps      = kSlowBitrate;
        paramsB.mBypassLinkLocal = true;
        nexus.SetNodeInfraIfLinkParams(nodeB.GetId(), paramsB);

        VerifyOrQuit(nexus.GetInfraIfLinkModel().IsEnabled());
        VerifyOrQuit(nexus.GetInfraIfLinkModel().IsEnabledFor(nodeA.GetId()));
        VerifyOrQuit(nexus.GetInfraIfLinkModel().IsEnabledFor(nodeB.GetId()));
        VerifyOrQuit(!nexus.GetInfraIfLinkModel().IsEnabledFor(nodeC.GetId()));

        t0 = nexus.GetNowMicro64();
        SendSeqUdp(nodeA, addrA, addrB, 1, kDataPktBytes);
        SendSeqUdp(nodeB, addrB, addrA, 2, kDataPktBytes);
        SendSeqUdp(nodeC, addrC, addrA, 3, kDataPktBytes);

        nexus.AdvanceTime(0);
        VerifyOrQuit(captureA.mArrivals.size() == 1);
        VerifyOrQuit((captureA.mArrivals[0].mSeq == 3) && (captureA.mArrivals[0].mTimeUs == t0));
        VerifyOrQuit(captureB.mArrivals.empty());

        nexus.AdvanceTime(200);
        expectedAtoB = kFastLatencyUs + InfraIfLinkModel::CalcTxDurationUs(kDataPktBytes, kFastBitrate);
        expectedBtoA = kSlowLatencyUs + InfraIfLinkModel::CalcTxDurationUs(kDataPktBytes, kSlowBitrate);

        VerifyOrQuit(captureB.mArrivals.size() == 1);
        VerifyOrQuit((captureB.mArrivals[0].mSeq == 1) && ((captureB.mArrivals[0].mTimeUs - t0) == expectedAtoB));
        VerifyOrQuit(captureA.mArrivals.size() == 2);
        VerifyOrQuit((captureA.mArrivals[1].mSeq == 2) && ((captureA.mArrivals[1].mTimeUs - t0) == expectedBtoA));

        t0 = nexus.GetNowMicro64();
        nodeA.mInfraIf.SendEchoRequest(addrA, addrB, kEchoId, kEchoPayload);
        nexus.AdvanceTime(200);

        expectedEchoRtt = (kFastLatencyUs + InfraIfLinkModel::CalcTxDurationUs(echoIp6Bytes, kFastBitrate)) +
                          (kSlowLatencyUs + InfraIfLinkModel::CalcTxDurationUs(echoIp6Bytes, kSlowBitrate));
        VerifyOrQuit(tracker.mCount == 1);
        VerifyOrQuit((tracker.mLastReplyUs - t0) == expectedEchoRtt);

        nexus.ClearNodeInfraIfLinkParams(nodeB.GetId());
        VerifyOrQuit(!nexus.GetInfraIfLinkModel().IsEnabledFor(nodeB.GetId()));

        captureA.mArrivals.clear();
        t0 = nexus.GetNowMicro64();
        SendSeqUdp(nodeB, addrB, addrA, 4, kDataPktBytes);
        nexus.AdvanceTime(0);
        VerifyOrQuit(captureA.mArrivals.size() == 1);
        VerifyOrQuit((captureA.mArrivals[0].mSeq == 4) && (captureA.mArrivals[0].mTimeUs == t0));

        sUdpCaptureA = nullptr;
        sUdpCaptureB = nullptr;
    }

    {
        static constexpr uint64_t kUplinkLatencyUs   = 40000;
        static constexpr uint64_t kUplinkBitrate     = 256000;
        static constexpr uint64_t kDownlinkLatencyUs = 10000;
        static constexpr uint64_t kDownlinkBitrate   = 10000000;
        static constexpr size_t   kClientPayloadSize = 4096;
        static constexpr size_t   kServerPayloadSize = 512;

        nexus.Reset();
        VerifyOrQuit(!nexus.GetInfraIfLinkModel().IsEnabled());

        {
            Node             &br1     = nexus.CreateNode();
            Node             &ed1     = nexus.CreateNode();
            Node             &wanHost = nexus.CreateNode();
            InfraIfLinkParams uplinkParams;
            InfraIfLinkParams downlinkParams;
            Ip6::Prefix       wanOmrPrefix;

            br1.SetName("BR_1");
            ed1.SetName("ED_1");
            wanHost.SetName("WAN_HOST");

            AllowLinkBetween(br1, ed1);

            EnableTrelMdnsIfNeeded(br1);
            EnableTrelMdnsIfNeeded(ed1);
            EnableTrelMdnsIfNeeded(wanHost);

            nexus.AdvanceTime(0);

            br1.Form();
            wanHost.Form();
            nexus.AdvanceTime(kFormNetworkTime);
            VerifyOrQuit(br1.Get<Mle::Mle>().IsLeader());
            VerifyOrQuit(wanHost.Get<Mle::Mle>().IsLeader());

            br1.Get<BorderRouter::InfraIf>().Init(kInfraIfIndex, true);
            br1.Get<BorderRouter::RoutingManager>().Init();
            SuccessOrQuit(br1.Get<BorderRouter::RoutingManager>().SetEnabled(true));

            wanHost.Get<BorderRouter::InfraIf>().Init(kInfraIfIndex, true);
            wanHost.Get<BorderRouter::RoutingManager>().Init();
            SuccessOrQuit(wanHost.Get<BorderRouter::RoutingManager>().SetEnabled(true));

            ed1.Join(br1, Node::kAsFed);
            nexus.AdvanceTime(kAttachAsFedTime);
            VerifyOrQuit(ed1.Get<Mle::Mle>().IsChild());

            nexus.AdvanceTime(kBrActionTime);

            SuccessOrQuit(wanHost.Get<BorderRouter::RoutingManager>().GetOmrPrefix(wanOmrPrefix));

            {
                const Ip6::Address  &wanHostOmr = wanHost.FindMatchingAddress(wanOmrPrefix.ToString().AsCString());
                TcpEndpointContext   serverCtx;
                TcpEndpointContext   clientCtx;
                TcpListenerContext   listenerCtx;
                Ip6::SockAddr        listenSockAddr;
                Ip6::SockAddr        serverSockAddr;
                std::vector<uint8_t> clientPayload(kClientPayloadSize);
                std::vector<uint8_t> serverPayload(kServerPayloadSize);
                otLinkedBuffer       clientSendBuf;
                otLinkedBuffer       serverSendBuf;
                uint64_t             connectStartUs;

                for (size_t i = 0; i < clientPayload.size(); i++)
                {
                    clientPayload[i] = static_cast<uint8_t>((i * 31 + 7) & 0xff);
                }

                for (size_t i = 0; i < serverPayload.size(); i++)
                {
                    serverPayload[i] = static_cast<uint8_t>((i * 17 + 3) & 0xff);
                }

                uplinkParams.mEnabled             = true;
                uplinkParams.mLatencyUs           = kUplinkLatencyUs;
                uplinkParams.mBitrateBps          = kUplinkBitrate;
                uplinkParams.mEcnThresholdPackets = 2;
                uplinkParams.mEcnThresholdDelayUs = 5000;
                uplinkParams.mBypassLinkLocal     = true;
                nexus.SetNodeInfraIfLinkParams(br1.GetId(), uplinkParams);

                downlinkParams.mEnabled             = true;
                downlinkParams.mLatencyUs           = kDownlinkLatencyUs;
                downlinkParams.mBitrateBps          = kDownlinkBitrate;
                downlinkParams.mEcnThresholdPackets = 2;
                downlinkParams.mBypassLinkLocal     = true;
                nexus.SetNodeInfraIfLinkParams(wanHost.GetId(), downlinkParams);
                nexus.GetInfraIfLinkModel().ResetStats();

                serverCtx.Initialize(wanHost);
                listenerCtx.Initialize(wanHost, serverCtx);

                listenSockAddr.Clear();
                listenSockAddr.SetPort(kTestTcpPort);
                SuccessOrQuit(listenerCtx.mListener.Listen(listenSockAddr));

                clientCtx.Initialize(ed1);

                serverSockAddr.Clear();
                serverSockAddr.SetAddress(wanHostOmr);
                serverSockAddr.SetPort(kTestTcpPort);

                connectStartUs = nexus.GetNowMicro64();
                SuccessOrQuit(clientCtx.mEndpoint.Connect(serverSockAddr, OT_TCP_CONNECT_NO_FAST_OPEN));

                nexus.AdvanceTime(45);
                VerifyOrQuit(!clientCtx.mEstablished);

                nexus.AdvanceTime(500);
                VerifyOrQuit(listenerCtx.mAcceptDone);
                VerifyOrQuit(serverCtx.mEstablished);
                VerifyOrQuit(clientCtx.mEstablished);
                VerifyOrQuit((clientCtx.mEstablishedUs - connectStartUs) >= (kUplinkLatencyUs + kDownlinkLatencyUs));

                ClearAllBytes(clientSendBuf);
                clientSendBuf.mData   = clientPayload.data();
                clientSendBuf.mLength = clientPayload.size();
                SuccessOrQuit(clientCtx.mEndpoint.SendByReference(clientSendBuf, 0));

                ClearAllBytes(serverSendBuf);
                serverSendBuf.mData   = serverPayload.data();
                serverSendBuf.mLength = serverPayload.size();
                SuccessOrQuit(serverCtx.mEndpoint.SendByReference(serverSendBuf, 0));

                nexus.AdvanceTime(3000);

                VerifyOrQuit(clientCtx.mSendDone);
                VerifyOrQuit(serverCtx.mSendDone);
                VerifyOrQuit(!clientCtx.mDisconnected);
                VerifyOrQuit(!serverCtx.mDisconnected);
                VerifyOrQuit(serverCtx.mReceivedData == clientPayload);
                VerifyOrQuit(clientCtx.mReceivedData == serverPayload);
                VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mEcnMarkedPackets > 0);
                VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
                VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 0);

                SuccessOrQuit(clientCtx.mEndpoint.Deinitialize());
                SuccessOrQuit(serverCtx.mEndpoint.Deinitialize());
                SuccessOrQuit(listenerCtx.mListener.Deinitialize());
            }
        }
    }
}

static void TestLifecycleSafety(void)
{
    static constexpr uint64_t kLatencyUs  = 50000;
    static constexpr uint64_t kBitrateBps = 400000;
    static constexpr uint16_t kPacketSize = 100;

    Core              nexus;
    InfraIfLinkParams params;

    Log("---------------------------------------------------------------------------------------");
    Log("TestLifecycleSafety");

    params.mEnabled         = true;
    params.mLatencyUs       = kLatencyUs;
    params.mBitrateBps      = kBitrateBps;
    params.mMaxQueuePackets = 16;
    nexus.SetInfraIfLinkParams(params);

    {
        Node             &nodeA = nexus.CreateNode();
        Node             &nodeB = nexus.CreateNode();
        Node             &nodeC = nexus.CreateNode();
        UdpCaptureContext captureC;
        uint32_t          nodeBId = nodeB.GetId();

        captureC.mTargetNodeId = nodeC.GetId();
        sUdpCaptureA           = nullptr;
        sUdpCaptureB           = &captureC;
        nodeC.mInfraIf.SetUdpHook(HandleTestUdpHook);

        for (uint32_t i = 0; i < 5; i++)
        {
            SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), i,
                       kPacketSize);
            SendSeqUdp(nodeB, nodeB.mInfraIf.GetLinkLocalAddress(), nodeA.mInfraIf.GetLinkLocalAddress(), 10 + i,
                       kPacketSize);
        }

        for (uint32_t i = 0; i < 2; i++)
        {
            SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeC.mInfraIf.GetLinkLocalAddress(), 20 + i,
                       kPacketSize);
        }

        nexus.AdvanceTime(1);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets > 0);

        {
            InfraIfLinkParams nodeBParams;

            nodeBParams.mEnabled   = true;
            nodeBParams.mLatencyUs = 12345;
            nexus.SetNodeInfraIfLinkParams(nodeBId, nodeBParams);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().HasNodeParams(nodeBId));
        }

        SuccessOrQuit(nexus.RemoveNode(nodeBId));
        VerifyOrQuit(!nexus.GetInfraIfLinkModel().HasNodeParams(nodeBId));
        nexus.AdvanceTime(200);
        sUdpCaptureB = nullptr;

        VerifyOrQuit(captureC.mArrivals.size() == 2);
        VerifyOrQuit(captureC.mArrivals[0].mSeq == 20);
        VerifyOrQuit(captureC.mArrivals[1].mSeq == 21);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 0);

        captureC.mArrivals.clear();
        sUdpCaptureB = &captureC;
        nexus.GetInfraIfLinkModel().ResetStats();

        for (uint32_t i = 0; i < 3; i++)
        {
            SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeC.mInfraIf.GetLinkLocalAddress(), 30 + i,
                       kPacketSize);
        }

        nexus.AdvanceTime(1);
        SuccessOrQuit(nexus.SetNodePowered(nodeC.GetId(), false));
        nexus.AdvanceTime(200);

        VerifyOrQuit(captureC.mArrivals.empty());
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 3);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);

        SuccessOrQuit(nexus.SetNodePowered(nodeC.GetId(), true));
        SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeC.mInfraIf.GetLinkLocalAddress(), 40, kPacketSize);
        nexus.AdvanceTime(200);
        VerifyOrQuit(captureC.mArrivals.size() == 1);
        VerifyOrQuit(captureC.mArrivals[0].mSeq == 40);

        captureC.mArrivals.clear();

        for (uint32_t i = 0; i < 5; i++)
        {
            SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeC.mInfraIf.GetLinkLocalAddress(), 50 + i,
                       kPacketSize);
        }

        nexus.AdvanceTime(1);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets > 0);

        nexus.Reset();
        sUdpCaptureB = nullptr;
    }

    {
        uint64_t nextEventUs = 0;

        VerifyOrQuit(!nexus.GetScheduler().GetNextEventTimeUs(nextEventUs));
        VerifyOrQuit(nexus.GetInfraIfLinkModel().IsEnabled());
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 0);
        nexus.AdvanceTime(200);
    }

    {
        Node &nodeA = nexus.CreateNode();
        Node &nodeB = nexus.CreateNode();

        for (uint32_t i = 0; i < 4; i++)
        {
            SendSeqUdp(nodeA, nodeA.mInfraIf.GetLinkLocalAddress(), nodeB.mInfraIf.GetLinkLocalAddress(), 100 + i,
                       kPacketSize);
        }

        nexus.AdvanceTime(1);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets > 0);
    }

    {
        static constexpr uint64_t kExtLatencyUs = 30000;
        static constexpr uint64_t kExtBitrate   = 400000;
        static constexpr uint16_t kExtPktSize   = 100;

        nexus.Reset();
        nexus.SetInfraIfLinkParams(InfraIfLinkParams{});
        VerifyOrQuit(!nexus.GetInfraIfLinkModel().IsEnabled());

        {
            Node                 &nodeRx    = nexus.CreateNode();
            ExternalNodeConfig    extConfig = ExternalNodeConfig{};
            ExternalNodeCallbacks extCbs    = ExternalNodeCallbacks{};
            uint32_t              extId     = kInvalidNodeId;
            Ip6::Address          extAddr;
            Ip6::Address          rxAddr;
            InfraIfLinkParams     extParams;
            Ip6CaptureContext     captureRx;
            std::vector<uint8_t>  pkt;
            uint64_t              t0;

            SuccessOrQuit(extAddr.FromString("2001:db8:3::1"));
            SuccessOrQuit(rxAddr.FromString("2001:db8:3::2"));
            nodeRx.mInfraIf.AddAddress(rxAddr);
            nodeRx.mInfraIf.SetIp6Hook(Ip6CaptureContext::HandleIp6, &captureRx);

            extConfig.mInfraIfEnabled = true;
            SuccessOrQuit(nexus.RegisterExternalNode(extConfig, extCbs, extId));

            extParams.mEnabled    = true;
            extParams.mLatencyUs  = kExtLatencyUs;
            extParams.mBitrateBps = kExtBitrate;
            nexus.SetNodeInfraIfLinkParams(extId, extParams);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().IsEnabled());
            VerifyOrQuit(nexus.GetInfraIfLinkModel().HasNodeParams(extId));

            pkt =
                BuildRawSeqUdpPacket(nodeRx, extAddr, rxAddr, 200, kExtPktSize, Ip6::kEcnNotCapable, Ip6::kDscpCs0, 0);
            SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extId, pkt.data(), static_cast<uint16_t>(pkt.size())));
            nexus.AdvanceTime(1);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 1);

            SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extId, false));
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().HasNodeParams(extId));
            VerifyOrQuit(nexus.GetInfraIfLinkModel().IsEnabledFor(extId));

            SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extId, true));
            SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extId, pkt.data(), static_cast<uint16_t>(pkt.size())));
            nexus.AdvanceTime(1);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 1);

            SuccessOrQuit(nexus.SetExternalNodePowered(extId, false));
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().HasNodeParams(extId));
            VerifyOrQuit(nexus.GetInfraIfLinkModel().IsEnabledFor(extId));

            nexus.AdvanceTime(100);
            captureRx.mEntries.clear();

            SuccessOrQuit(nexus.SetExternalNodePowered(extId, true));
            pkt =
                BuildRawSeqUdpPacket(nodeRx, extAddr, rxAddr, 201, kExtPktSize, Ip6::kEcnNotCapable, Ip6::kDscpCs0, 0);
            t0 = nexus.GetNowMicro64();
            SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extId, pkt.data(), static_cast<uint16_t>(pkt.size())));
            nexus.AdvanceTime(100);

            VerifyOrQuit(captureRx.mEntries.size() == 1);
            VerifyOrQuit(captureRx.mEntries[0].mSeq == 201);
            VerifyOrQuit((captureRx.mEntries[0].mTimeUs - t0) ==
                         (kExtLatencyUs + InfraIfLinkModel::CalcTxDurationUs(kExtPktSize, kExtBitrate)));

            SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extId, pkt.data(), static_cast<uint16_t>(pkt.size())));
            nexus.AdvanceTime(1);
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 1);

            SuccessOrQuit(nexus.UnregisterExternalNode(extId));
            VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
            VerifyOrQuit(!nexus.GetInfraIfLinkModel().HasNodeParams(extId));
            VerifyOrQuit(!nexus.GetInfraIfLinkModel().IsEnabled());

            nodeRx.mInfraIf.SetIp6Hook(nullptr, nullptr);
        }
    }
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestCalcTxDurationAndParamValidation();
    ot::Nexus::TestEcnThresholdsUnit();
    ot::Nexus::TestPerNodeParamsUnit();
    ot::Nexus::TestDisabledDefault();
    ot::Nexus::TestPropagationDelay();
    ot::Nexus::TestJitterFifoAndReorder();
    ot::Nexus::TestBitrateQueueTailDropAndFullDuplex();
    ot::Nexus::TestDeterministicLoss();
    ot::Nexus::TestBypassLinkLocal();
    ot::Nexus::TestEcnMarkingEndToEnd();
    ot::Nexus::TestAsymmetricLinkAndEndToEndTcpWithEcn();
    ot::Nexus::TestEndToEndThreadBrWanTcpAndEcho();
    ot::Nexus::TestLifecycleSafety();
    printf("All tests passed\n");
    return 0;
}
