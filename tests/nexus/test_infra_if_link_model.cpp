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
        ClearAllBytes(mReceivedData);
        mReceivedLength = 0;
        mEstablished    = false;
        mEstablishedUs  = 0;
        mSendDone       = false;
        mDisconnected   = false;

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
                VerifyOrQuit((context->mReceivedLength + buffer->mLength) <= sizeof(context->mReceivedData));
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
        OT_UNUSED_VARIABLE(aReason);

        TcpEndpointContext *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mDisconnected = true;
    }

    Ip6::Tcp::Endpoint mEndpoint;
    uint8_t            mReceiveBuffer[OT_TCP_RECEIVE_BUFFER_SIZE_FEW_HOPS];
    uint8_t            mReceivedData[128];
    size_t             mReceivedLength;
    bool               mEstablished;
    uint64_t           mEstablishedUs;
    bool               mSendDone;
    bool               mDisconnected;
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
            VerifyOrQuit(serverCtx.mReceivedLength == (sizeof(kClientMsg) - 1));
            VerifyOrQuit(memcmp(serverCtx.mReceivedData, kClientMsg, sizeof(kClientMsg) - 1) == 0);
            VerifyOrQuit(clientCtx.mReceivedLength == (sizeof(kServerMsg) - 1));
            VerifyOrQuit(memcmp(clientCtx.mReceivedData, kServerMsg, sizeof(kServerMsg) - 1) == 0);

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

        SuccessOrQuit(nexus.RemoveNode(nodeBId));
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
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestCalcTxDurationAndParamValidation();
    ot::Nexus::TestDisabledDefault();
    ot::Nexus::TestPropagationDelay();
    ot::Nexus::TestJitterFifoAndReorder();
    ot::Nexus::TestBitrateQueueTailDropAndFullDuplex();
    ot::Nexus::TestDeterministicLoss();
    ot::Nexus::TestBypassLinkLocal();
    ot::Nexus::TestEndToEndThreadBrWanTcpAndEcho();
    ot::Nexus::TestLifecycleSafety();
    printf("All tests passed\n");
    return 0;
}
