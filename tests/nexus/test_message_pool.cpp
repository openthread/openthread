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
#include <string.h>

#include "net/tcp6.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

#define OT_NEXUS_FIXED_MESSAGE_POOL \
    (!OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT)

namespace ot {
namespace Nexus {

static uint16_t GetCurrentUsedBuffers(Node &aNode)
{
    Instance::BufferInfo bufferInfo;

#if OT_NEXUS_FIXED_MESSAGE_POOL
    aNode.GetBufferInfo(bufferInfo);
    VerifyOrQuit(bufferInfo.mTotalBuffers == OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);
    VerifyOrQuit(bufferInfo.mFreeBuffers <= bufferInfo.mTotalBuffers);

    return bufferInfo.mTotalBuffers - bufferInfo.mFreeBuffers;
#else
    // Resetting the watermark synchronizes `mMaxUsedBuffers` to live `mNumAllocated`.
    aNode.ResetBufferInfo();
    aNode.GetBufferInfo(bufferInfo);

    return bufferInfo.mMaxUsedBuffers;
#endif
}

static void TestBufferInfoAndExhaustion(void)
{
    Core                 nexus;
    Node                &node = nexus.CreateNode();
    Instance::BufferInfo bufferInfo;
    MessageQueue         queue;

    Log("---------------------------------------------------------------------------------------");
    Log("TestBufferInfoAndExhaustion()");

    nexus.AdvanceTime(0);
    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    node.GetBufferInfo(bufferInfo);

#if OT_NEXUS_FIXED_MESSAGE_POOL
    {
        uint16_t          preDrainFree = bufferInfo.mFreeBuffers;
        uint16_t          preDrainUsed = bufferInfo.mTotalBuffers - preDrainFree;
        uint16_t          probeCount   = Min<uint16_t>(4, preDrainFree);
        uint16_t          drainedCount = 0;
        OwnedPtr<Message> ownedMsg;

        VerifyOrQuit(bufferInfo.mTotalBuffers == OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);
        VerifyOrQuit(preDrainFree > 0);
        VerifyOrQuit(preDrainFree <= bufferInfo.mTotalBuffers);

        node.ResetBufferInfo();
        node.GetBufferInfo(bufferInfo);
        VerifyOrQuit(bufferInfo.mMaxUsedBuffers == preDrainUsed);

        for (uint16_t i = 0; i < probeCount; i++)
        {
            Message *message = node.Get<MessagePool>().Allocate(Message::kTypeOther);

            VerifyOrQuit(message != nullptr);
            queue.Enqueue(*message);
        }

        node.GetBufferInfo(bufferInfo);
        VerifyOrQuit(bufferInfo.mFreeBuffers == preDrainFree - probeCount);
        VerifyOrQuit(bufferInfo.mMaxUsedBuffers == preDrainUsed + probeCount);

        for (uint16_t i = 0; i < probeCount / 2; i++)
        {
            Message *head = queue.GetHead();

            VerifyOrQuit(head != nullptr);
            queue.DequeueAndFree(*head);
        }

        node.GetBufferInfo(bufferInfo);
        VerifyOrQuit(bufferInfo.mFreeBuffers == preDrainFree - (probeCount - (probeCount / 2)));
        VerifyOrQuit(bufferInfo.mMaxUsedBuffers == preDrainUsed + probeCount);

        queue.DequeueAndFreeAll();
        node.GetBufferInfo(bufferInfo);
        VerifyOrQuit(bufferInfo.mFreeBuffers == preDrainFree);
        VerifyOrQuit(bufferInfo.mMaxUsedBuffers == preDrainUsed + probeCount);

        node.ResetBufferInfo();
        node.GetBufferInfo(bufferInfo);
        VerifyOrQuit(bufferInfo.mMaxUsedBuffers == preDrainUsed);

        while (true)
        {
            Message *message = node.Get<MessagePool>().Allocate(Message::kTypeOther);

            if (message == nullptr)
            {
                break;
            }

            queue.Enqueue(*message);
            drainedCount++;
            VerifyOrQuit(drainedCount <= OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);
        }

        VerifyOrQuit(drainedCount == preDrainFree);

        node.GetBufferInfo(bufferInfo);
        VerifyOrQuit(bufferInfo.mTotalBuffers == OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);
        VerifyOrQuit(bufferInfo.mFreeBuffers == 0);
        VerifyOrQuit(bufferInfo.mMaxUsedBuffers == OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);

        VerifyOrQuit(node.Get<MessagePool>().Allocate(Message::kTypeIp6) == nullptr);
        VerifyOrQuit(node.Get<MessagePool>().Allocate(Message::kTypeIp6, ownedMsg) == kErrorNoBufs);
        VerifyOrQuit(ownedMsg == nullptr);

        queue.DequeueAndFreeAll();

        node.GetBufferInfo(bufferInfo);
        VerifyOrQuit(bufferInfo.mFreeBuffers == preDrainFree);
        VerifyOrQuit(bufferInfo.mMaxUsedBuffers == OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);

        node.ResetBufferInfo();
        node.GetBufferInfo(bufferInfo);
        VerifyOrQuit(bufferInfo.mMaxUsedBuffers == preDrainUsed);

        SuccessOrQuit(node.Get<MessagePool>().Allocate(Message::kTypeOther, ownedMsg));
        VerifyOrQuit(ownedMsg != nullptr);
        ownedMsg.Free();

        node.GetBufferInfo(bufferInfo);
        VerifyOrQuit(bufferInfo.mFreeBuffers == preDrainFree);
        VerifyOrQuit(GetCurrentUsedBuffers(node) == preDrainUsed);
    }
#else
    {
        static constexpr uint16_t kProbeCount = 4;

        uint16_t baselineUsed;

#if OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && OPENTHREAD_CONFIG_HEAP_EXTERNAL_ENABLE
        VerifyOrQuit(bufferInfo.mTotalBuffers == NumericLimits<uint16_t>::kMax);
        VerifyOrQuit(bufferInfo.mFreeBuffers == NumericLimits<uint16_t>::kMax);
#else
        VerifyOrQuit(bufferInfo.mTotalBuffers > 0);
        VerifyOrQuit(bufferInfo.mFreeBuffers > 0);
#endif

        baselineUsed = GetCurrentUsedBuffers(node);

        for (uint16_t i = 0; i < kProbeCount; i++)
        {
            Message *message = node.Get<MessagePool>().Allocate(Message::kTypeOther);

            VerifyOrQuit(message != nullptr);
            queue.Enqueue(*message);
        }

        node.GetBufferInfo(bufferInfo);
        VerifyOrQuit(bufferInfo.mMaxUsedBuffers == baselineUsed + kProbeCount);

        queue.DequeueAndFreeAll();
        VerifyOrQuit(GetCurrentUsedBuffers(node) == baselineUsed);
    }
#endif // OT_NEXUS_FIXED_MESSAGE_POOL
}

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

static constexpr uint32_t kFormNetworkTime     = 13 * 1000;
static constexpr uint32_t kAttachToRouterTime  = 200 * 1000;
static constexpr uint32_t kCoapCacheExpireTime = 260 * 1000;
static constexpr uint32_t kSettleTime          = 5 * 1000;
static constexpr uint16_t kUdpEchoPort         = 23456;
static constexpr uint16_t kUdpLargePayloadLen  = 600;
static constexpr uint16_t kMaxUdpPayloadLen    = 1024;

static void FillPattern(uint8_t *aBuffer, size_t aLength, uint8_t aSeed)
{
    for (size_t i = 0; i < aLength; i++)
    {
        aBuffer[i] = static_cast<uint8_t>((i * 37u + aSeed) & 0xffu);
    }
}

struct UdpEchoServerContext
{
    static void HandleReceive(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
    {
        UdpEchoServerContext *context = static_cast<UdpEchoServerContext *>(aContext);
        const Message        &request = AsCoreType(aMessage);
        uint16_t              length  = request.DetermineLengthAfterOffset();
        OwnedPtr<Message>     reply;
        Ip6::MessageInfo      replyInfo;
        uint8_t               buffer[kMaxUdpPayloadLen];

        VerifyOrQuit(context != nullptr);
        VerifyOrQuit(length <= sizeof(buffer));
        SuccessOrQuit(request.Read(request.GetOffset(), buffer, length));

        reply.Reset(context->mSocket->NewMessage());
        VerifyOrQuit(reply != nullptr);
        SuccessOrQuit(reply->AppendBytes(buffer, length));

        replyInfo.SetPeerAddr(AsCoreType(aMessageInfo).GetPeerAddr());
        replyInfo.SetPeerPort(AsCoreType(aMessageInfo).GetPeerPort());
        SuccessOrQuit(context->mSocket->SendTo(reply.PassOwnership(), replyInfo));
        context->mEchoedCount++;
    }

    Ip6::Udp::Socket *mSocket;
    uint16_t          mEchoedCount;
};

struct UdpEchoClientContext
{
    static void HandleReceive(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
    {
        OT_UNUSED_VARIABLE(aMessageInfo);

        UdpEchoClientContext *context = static_cast<UdpEchoClientContext *>(aContext);
        const Message        &reply   = AsCoreType(aMessage);
        uint16_t              length  = reply.DetermineLengthAfterOffset();

        VerifyOrQuit(context != nullptr);
        VerifyOrQuit(length == context->mExpectedLength);
        VerifyOrQuit(reply.CompareBytes(reply.GetOffset(), context->mExpectedPayload, length));
        context->mReceivedCount++;
    }

    const uint8_t *mExpectedPayload;
    uint16_t       mExpectedLength;
    uint16_t       mReceivedCount;
};

#if OPENTHREAD_CONFIG_TCP_ENABLE

static constexpr uint16_t kTcpPort           = 12345;
static constexpr size_t   kTcpTransferLength = 1024;
static constexpr size_t   kTcpMaxDataLength  = 2048;

struct TcpEndpointContext
{
    void Initialize(Node &aNode)
    {
        otTcpEndpointInitializeArgs args;

        ClearAllBytes(mEndpoint);
        ClearAllBytes(mReceiveBuffer);
        ClearAllBytes(mReceivedData);
        mReceivedLength = 0;
        mSendDoneCount  = 0;
        mEstablished    = false;
        mEndOfStream    = false;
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
        context->mEstablished = true;
    }

    static void HandleSendDone(otTcpEndpoint *aEndpoint, otLinkedBuffer *aData)
    {
        OT_UNUSED_VARIABLE(aData);

        TcpEndpointContext *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mSendDoneCount++;
    }

    static void HandleReceiveAvailable(otTcpEndpoint *aEndpoint,
                                       size_t         aBytesAvailable,
                                       bool           aEndOfStream,
                                       size_t         aBytesRemaining)
    {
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
                VerifyOrQuit(context->mReceivedLength + buffer->mLength <= sizeof(context->mReceivedData));
                memcpy(&context->mReceivedData[context->mReceivedLength], buffer->mData, buffer->mLength);
                context->mReceivedLength += buffer->mLength;
                total += buffer->mLength;
            }

            VerifyOrQuit(total == aBytesAvailable);
            SuccessOrQuit(context->mEndpoint.CommitReceive(total, 0));
        }

        if (aEndOfStream)
        {
            context->mEndOfStream = true;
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
    uint8_t            mReceivedData[kTcpMaxDataLength];
    size_t             mReceivedLength;
    uint16_t           mSendDoneCount;
    bool               mEstablished;
    bool               mEndOfStream;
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

#endif // OPENTHREAD_CONFIG_TCP_ENABLE

static void FormTwoNodeNetwork(Core &aNexus, Node &aServer, Node &aClient)
{
    aServer.SetName("SERVER");
    aClient.SetName("CLIENT");

    AllowLinkBetween(aServer, aClient);

    aNexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    aServer.Form();
    aNexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(aServer.Get<Mle::Mle>().IsLeader());

    aClient.Join(aServer);
    aNexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(aClient.Get<Mle::Mle>().IsRouter());

    // Resolve peer ML-EIDs into the AddressResolver cache and let TMF CoAP
    // cached responses expire so both nodes start from a zero-buffer baseline.
    aNexus.SendAndVerifyEchoRequest(aClient, aServer.Get<Mle::Mle>().GetMeshLocalEid());
    aNexus.SendAndVerifyEchoRequest(aServer, aClient.Get<Mle::Mle>().GetMeshLocalEid());
    aNexus.AdvanceTime(kCoapCacheExpireTime);
}

static void TestTransferNoBufferLeak(void)
{
    static constexpr uint16_t kSmallPayloadLen = 64;

    Core                 nexus;
    Node                &server = nexus.CreateNode();
    Node                &client = nexus.CreateNode();
    uint16_t             serverBaseline;
    uint16_t             clientBaseline;
    Instance::BufferInfo serverInfo;
    Instance::BufferInfo clientInfo;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTransferNoBufferLeak()");

    FormTwoNodeNetwork(nexus, server, client);

    serverBaseline = GetCurrentUsedBuffers(server);
    clientBaseline = GetCurrentUsedBuffers(client);
    VerifyOrQuit(serverBaseline == 0);
    VerifyOrQuit(clientBaseline == 0);

    Log("Verify UDP echo exchange (small and multi-buffer) returns to baseline");
    {
        UdpEchoServerContext serverUdpCtx{nullptr, 0};
        UdpEchoClientContext clientUdpCtx{nullptr, 0, 0};
        Ip6::Udp::Socket     serverSocket(server, UdpEchoServerContext::HandleReceive, &serverUdpCtx);
        Ip6::Udp::Socket     clientSocket(client, UdpEchoClientContext::HandleReceive, &clientUdpCtx);
        uint8_t              smallPayload[kSmallPayloadLen];
        uint8_t              largePayload[kUdpLargePayloadLen];
        Ip6::MessageInfo     messageInfo;
        OwnedPtr<Message>    message;

        serverUdpCtx.mSocket = &serverSocket;

        FillPattern(smallPayload, sizeof(smallPayload), 0x11);
        FillPattern(largePayload, sizeof(largePayload), 0x5a);

        SuccessOrQuit(serverSocket.Open(Ip6::kNetifThreadInternal));
        SuccessOrQuit(serverSocket.Bind(kUdpEchoPort));
        SuccessOrQuit(clientSocket.Open(Ip6::kNetifThreadInternal));

        server.ResetBufferInfo();
        client.ResetBufferInfo();

        messageInfo.SetPeerAddr(server.Get<Mle::Mle>().GetMeshLocalEid());
        messageInfo.SetPeerPort(kUdpEchoPort);

        clientUdpCtx.mExpectedPayload = smallPayload;
        clientUdpCtx.mExpectedLength  = sizeof(smallPayload);
        message.Reset(clientSocket.NewMessage());
        VerifyOrQuit(message != nullptr);
        SuccessOrQuit(message->AppendBytes(smallPayload, sizeof(smallPayload)));
        SuccessOrQuit(clientSocket.SendTo(message.PassOwnership(), messageInfo));
        nexus.AdvanceTime(2 * 1000);
        VerifyOrQuit(serverUdpCtx.mEchoedCount == 1);
        VerifyOrQuit(clientUdpCtx.mReceivedCount == 1);

        clientUdpCtx.mExpectedPayload = largePayload;
        clientUdpCtx.mExpectedLength  = sizeof(largePayload);
        message.Reset(clientSocket.NewMessage());
        VerifyOrQuit(message != nullptr);
        SuccessOrQuit(message->AppendBytes(largePayload, sizeof(largePayload)));
        SuccessOrQuit(clientSocket.SendTo(message.PassOwnership(), messageInfo));
        nexus.AdvanceTime(2 * 1000);
        VerifyOrQuit(serverUdpCtx.mEchoedCount == 2);
        VerifyOrQuit(clientUdpCtx.mReceivedCount == 2);

        SuccessOrQuit(clientSocket.Close());
        SuccessOrQuit(serverSocket.Close());

        server.GetBufferInfo(serverInfo);
        client.GetBufferInfo(clientInfo);
        VerifyOrQuit(serverInfo.mMaxUsedBuffers > serverBaseline);
        VerifyOrQuit(clientInfo.mMaxUsedBuffers > clientBaseline);

        nexus.AdvanceTime(kSettleTime);

        VerifyOrQuit(GetCurrentUsedBuffers(server) == serverBaseline);
        VerifyOrQuit(GetCurrentUsedBuffers(client) == clientBaseline);
    }

#if OPENTHREAD_CONFIG_TCP_ENABLE
    Log("Verify bidirectional TCP transfer returns to baseline");
    {
        TcpEndpointContext serverCtx;
        TcpEndpointContext clientCtx;
        TcpListenerContext listenerCtx;
        Ip6::SockAddr      listenAddr;
        Ip6::SockAddr      serverAddr;
        uint8_t            clientPayload[kTcpTransferLength];
        uint8_t            serverPayload[kTcpTransferLength];
        otLinkedBuffer     clientChunk1;
        otLinkedBuffer     clientChunk2;
        otLinkedBuffer     serverChunk;

        FillPattern(clientPayload, sizeof(clientPayload), 0x33);
        FillPattern(serverPayload, sizeof(serverPayload), 0x77);

        serverCtx.Initialize(server);
        listenerCtx.Initialize(server, serverCtx);
        clientCtx.Initialize(client);

        listenAddr.Clear();
        listenAddr.SetPort(kTcpPort);
        SuccessOrQuit(listenerCtx.mListener.Listen(listenAddr));

        server.ResetBufferInfo();
        client.ResetBufferInfo();

        serverAddr.Clear();
        serverAddr.SetAddress(server.Get<Mle::Mle>().GetMeshLocalEid());
        serverAddr.SetPort(kTcpPort);
        SuccessOrQuit(clientCtx.mEndpoint.Connect(serverAddr, OT_TCP_CONNECT_NO_FAST_OPEN));

        nexus.AdvanceTime(2 * 1000);
        VerifyOrQuit(listenerCtx.mAcceptDone);
        VerifyOrQuit(serverCtx.mEstablished);
        VerifyOrQuit(clientCtx.mEstablished);

        ClearAllBytes(clientChunk1);
        clientChunk1.mData   = clientPayload;
        clientChunk1.mLength = sizeof(clientPayload) / 2;

        ClearAllBytes(clientChunk2);
        clientChunk2.mData   = clientPayload + (sizeof(clientPayload) / 2);
        clientChunk2.mLength = sizeof(clientPayload) - clientChunk1.mLength;

        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(clientChunk1, OT_TCP_SEND_MORE_TO_COME));
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(clientChunk2, 0));

        nexus.AdvanceTime(5 * 1000);
        VerifyOrQuit(clientCtx.mSendDoneCount == 2);
        VerifyOrQuit(serverCtx.mReceivedLength == sizeof(clientPayload));
        VerifyOrQuit(memcmp(serverCtx.mReceivedData, clientPayload, sizeof(clientPayload)) == 0);

        ClearAllBytes(serverChunk);
        serverChunk.mData   = serverPayload;
        serverChunk.mLength = sizeof(serverPayload);
        SuccessOrQuit(serverCtx.mEndpoint.SendByReference(serverChunk, 0));

        nexus.AdvanceTime(5 * 1000);
        VerifyOrQuit(serverCtx.mSendDoneCount == 1);
        VerifyOrQuit(clientCtx.mReceivedLength == sizeof(serverPayload));
        VerifyOrQuit(memcmp(clientCtx.mReceivedData, serverPayload, sizeof(serverPayload)) == 0);

        SuccessOrQuit(clientCtx.mEndpoint.SendEndOfStream());
        SuccessOrQuit(serverCtx.mEndpoint.SendEndOfStream());
        nexus.AdvanceTime(5 * 1000);
        VerifyOrQuit(serverCtx.mEndOfStream);
        VerifyOrQuit(clientCtx.mEndOfStream);

        SuccessOrQuit(clientCtx.mEndpoint.Deinitialize());
        SuccessOrQuit(serverCtx.mEndpoint.Deinitialize());
        SuccessOrQuit(listenerCtx.mListener.StopListening());
        SuccessOrQuit(listenerCtx.mListener.Deinitialize());

        server.GetBufferInfo(serverInfo);
        client.GetBufferInfo(clientInfo);
        VerifyOrQuit(serverInfo.mMaxUsedBuffers > serverBaseline);
        VerifyOrQuit(clientInfo.mMaxUsedBuffers > clientBaseline);

        nexus.AdvanceTime(kSettleTime);

        VerifyOrQuit(GetCurrentUsedBuffers(server) == serverBaseline);
        VerifyOrQuit(GetCurrentUsedBuffers(client) == clientBaseline);
    }
#endif // OPENTHREAD_CONFIG_TCP_ENABLE

    nexus.SendAndVerifyEchoRequest(client, server.Get<Mle::Mle>().GetMeshLocalEid());
}

#if OT_NEXUS_FIXED_MESSAGE_POOL
static uint16_t DrainMessagePool(Node &aNode, MessageQueue &aQueue, uint16_t aKeepFreeBuffers)
{
    uint16_t drainedCount = 0;

    while (aNode.Get<MessagePool>().GetFreeBufferCount() > aKeepFreeBuffers)
    {
        Message *message = aNode.Get<MessagePool>().Allocate(Message::kTypeOther);

        VerifyOrQuit(message != nullptr);
        aQueue.Enqueue(*message);
        drainedCount++;
        VerifyOrQuit(drainedCount <= OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);
    }

    return drainedCount;
}

static void TestTightBufferPressure(void)
{
    static constexpr uint16_t kUdpHeadroomBuffers = 2;

    Core                 nexus;
    Node                &server = nexus.CreateNode();
    Node                &client = nexus.CreateNode();
    uint16_t             serverBaselineFree;
    uint16_t             clientBaselineFree;
    MessageQueue         heldQueue;
    UdpEchoServerContext serverUdpCtx{nullptr, 0};
    UdpEchoClientContext clientUdpCtx{nullptr, 0, 0};
    Ip6::Udp::Socket     serverSocket(server, UdpEchoServerContext::HandleReceive, &serverUdpCtx);
    Ip6::Udp::Socket     clientSocket(client, UdpEchoClientContext::HandleReceive, &clientUdpCtx);
    uint8_t              udpPayload[kMaxUdpPayloadLen];
    Ip6::MessageInfo     messageInfo;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTightBufferPressure()");

    FormTwoNodeNetwork(nexus, server, client);

    serverBaselineFree = server.Get<MessagePool>().GetFreeBufferCount();
    clientBaselineFree = client.Get<MessagePool>().GetFreeBufferCount();
    VerifyOrQuit(serverBaselineFree == OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);
    VerifyOrQuit(clientBaselineFree == OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);
    VerifyOrQuit(serverBaselineFree > kUdpHeadroomBuffers);
    VerifyOrQuit(clientBaselineFree > kUdpHeadroomBuffers);

    serverUdpCtx.mSocket = &serverSocket;
    FillPattern(udpPayload, sizeof(udpPayload), 0x9c);

    SuccessOrQuit(serverSocket.Open(Ip6::kNetifThreadInternal));
    SuccessOrQuit(serverSocket.Bind(kUdpEchoPort));
    SuccessOrQuit(clientSocket.Open(Ip6::kNetifThreadInternal));

    messageInfo.SetPeerAddr(server.Get<Mle::Mle>().GetMeshLocalEid());
    messageInfo.SetPeerPort(kUdpEchoPort);

    Log("Verify UDP kErrorNoBufs under tight pool and recovery after release");
    VerifyOrQuit(DrainMessagePool(client, heldQueue, kUdpHeadroomBuffers) > 0);
    VerifyOrQuit(client.Get<MessagePool>().GetFreeBufferCount() == kUdpHeadroomBuffers);

    {
        OwnedPtr<Message> message(clientSocket.NewMessage());

        VerifyOrQuit(message != nullptr);
        VerifyOrQuit(message->AppendBytes(udpPayload, sizeof(udpPayload)) == kErrorNoBufs);
        message.Free();
    }

    VerifyOrQuit(client.Get<MessagePool>().GetFreeBufferCount() == kUdpHeadroomBuffers);

    VerifyOrQuit(DrainMessagePool(client, heldQueue, 0) == kUdpHeadroomBuffers);
    VerifyOrQuit(client.Get<MessagePool>().GetFreeBufferCount() == 0);
    VerifyOrQuit(clientSocket.NewMessage() == nullptr);
    nexus.AdvanceTime(200);

    heldQueue.DequeueAndFreeAll();
    VerifyOrQuit(client.Get<MessagePool>().GetFreeBufferCount() == clientBaselineFree);

    clientUdpCtx.mExpectedPayload = udpPayload;
    clientUdpCtx.mExpectedLength  = sizeof(udpPayload);
    {
        OwnedPtr<Message> message(clientSocket.NewMessage());

        VerifyOrQuit(message != nullptr);
        SuccessOrQuit(message->AppendBytes(udpPayload, sizeof(udpPayload)));
        SuccessOrQuit(clientSocket.SendTo(message.PassOwnership(), messageInfo));
    }

    nexus.AdvanceTime(2 * 1000);
    VerifyOrQuit(serverUdpCtx.mEchoedCount == 1);
    VerifyOrQuit(clientUdpCtx.mReceivedCount == 1);

    SuccessOrQuit(clientSocket.Close());
    SuccessOrQuit(serverSocket.Close());
    nexus.AdvanceTime(kSettleTime);
    VerifyOrQuit(client.Get<MessagePool>().GetFreeBufferCount() == clientBaselineFree);
    VerifyOrQuit(server.Get<MessagePool>().GetFreeBufferCount() == serverBaselineFree);

#if OPENTHREAD_CONFIG_TCP_ENABLE
    Log("Verify TCP backpressure and retransmission recovery under tight buffer pressure");
    {
        TcpEndpointContext serverCtx;
        TcpEndpointContext clientCtx;
        TcpListenerContext listenerCtx;
        Ip6::SockAddr      listenAddr;
        Ip6::SockAddr      serverAddr;
        uint8_t            payload1[kTcpTransferLength];
        uint8_t            payload2[kTcpTransferLength];
        otLinkedBuffer     sendBuf1;
        otLinkedBuffer     sendBuf2;

        FillPattern(payload1, sizeof(payload1), 0x24);
        FillPattern(payload2, sizeof(payload2), 0x68);

        serverCtx.Initialize(server);
        listenerCtx.Initialize(server, serverCtx);
        clientCtx.Initialize(client);

        listenAddr.Clear();
        listenAddr.SetPort(kTcpPort);
        SuccessOrQuit(listenerCtx.mListener.Listen(listenAddr));

        serverAddr.Clear();
        serverAddr.SetAddress(server.Get<Mle::Mle>().GetMeshLocalEid());
        serverAddr.SetPort(kTcpPort);
        SuccessOrQuit(clientCtx.mEndpoint.Connect(serverAddr, OT_TCP_CONNECT_NO_FAST_OPEN));

        nexus.AdvanceTime(2 * 1000);
        VerifyOrQuit(listenerCtx.mAcceptDone);
        VerifyOrQuit(serverCtx.mEstablished);
        VerifyOrQuit(clientCtx.mEstablished);

        Log("TCP pressure phase 1: zero free buffers");
        VerifyOrQuit(DrainMessagePool(client, heldQueue, 0) > 0);
        VerifyOrQuit(client.Get<MessagePool>().GetFreeBufferCount() == 0);

        ClearAllBytes(sendBuf1);
        sendBuf1.mData   = payload1;
        sendBuf1.mLength = sizeof(payload1);
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuf1, 0));

        nexus.AdvanceTime(500);
        VerifyOrQuit(!clientCtx.mDisconnected);
        VerifyOrQuit(!serverCtx.mDisconnected);
        VerifyOrQuit(clientCtx.mSendDoneCount == 0);
        VerifyOrQuit(serverCtx.mReceivedLength == 0);

        heldQueue.DequeueAndFreeAll();
        nexus.AdvanceTime(15 * 1000);
        VerifyOrQuit(clientCtx.mSendDoneCount == 1);
        VerifyOrQuit(serverCtx.mReceivedLength == sizeof(payload1));
        VerifyOrQuit(memcmp(serverCtx.mReceivedData, payload1, sizeof(payload1)) == 0);

        Log("TCP pressure phase 2: one free buffer");
        VerifyOrQuit(DrainMessagePool(client, heldQueue, 1) > 0);
        VerifyOrQuit(client.Get<MessagePool>().GetFreeBufferCount() == 1);

        ClearAllBytes(sendBuf2);
        sendBuf2.mData   = payload2;
        sendBuf2.mLength = sizeof(payload2);
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuf2, 0));

        nexus.AdvanceTime(500);
        VerifyOrQuit(!clientCtx.mDisconnected);
        VerifyOrQuit(!serverCtx.mDisconnected);
        VerifyOrQuit(clientCtx.mSendDoneCount == 1);
        VerifyOrQuit(serverCtx.mReceivedLength == sizeof(payload1));
        VerifyOrQuit(client.Get<MessagePool>().GetFreeBufferCount() == 1);

        heldQueue.DequeueAndFreeAll();
        nexus.AdvanceTime(15 * 1000);
        VerifyOrQuit(clientCtx.mSendDoneCount == 2);
        VerifyOrQuit(serverCtx.mReceivedLength == sizeof(payload1) + sizeof(payload2));
        VerifyOrQuit(memcmp(serverCtx.mReceivedData + sizeof(payload1), payload2, sizeof(payload2)) == 0);

        SuccessOrQuit(clientCtx.mEndpoint.SendEndOfStream());
        SuccessOrQuit(serverCtx.mEndpoint.SendEndOfStream());
        nexus.AdvanceTime(5 * 1000);
        VerifyOrQuit(serverCtx.mEndOfStream);
        VerifyOrQuit(clientCtx.mEndOfStream);

        SuccessOrQuit(clientCtx.mEndpoint.Deinitialize());
        SuccessOrQuit(serverCtx.mEndpoint.Deinitialize());
        SuccessOrQuit(listenerCtx.mListener.StopListening());
        SuccessOrQuit(listenerCtx.mListener.Deinitialize());

        nexus.AdvanceTime(kSettleTime);
        VerifyOrQuit(client.Get<MessagePool>().GetFreeBufferCount() == clientBaselineFree);
        VerifyOrQuit(server.Get<MessagePool>().GetFreeBufferCount() == serverBaselineFree);
    }
#endif // OPENTHREAD_CONFIG_TCP_ENABLE

    VerifyOrQuit(server.Get<Mle::Mle>().IsLeader());
    VerifyOrQuit(client.Get<Mle::Mle>().IsRouter());
    nexus.SendAndVerifyEchoRequest(client, server.Get<Mle::Mle>().GetMeshLocalEid());
}
#endif // OT_NEXUS_FIXED_MESSAGE_POOL

#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestBufferInfoAndExhaustion();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    ot::Nexus::TestTransferNoBufferLeak();
#if OT_NEXUS_FIXED_MESSAGE_POOL
    ot::Nexus::TestTightBufferPressure();
#endif
#endif
    printf("All tests passed\n");
    return 0;
}
