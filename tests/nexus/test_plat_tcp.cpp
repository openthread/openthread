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
#include <vector>

#include "net/plat_tcp.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

using SockAddr         = Ip6::PlatTcp::SockAddr;
using Listener         = Ip6::PlatTcp::Listener;
using Connection       = Ip6::PlatTcp::Connection;
using DisconnectReason = Ip6::PlatTcp::DisconnectReason;

static constexpr uint32_t kInfraIfIndex      = 1;
static constexpr uint32_t kFormTime          = 13 * 1000;
static constexpr uint32_t kJoinTime          = 200 * 1000;
static constexpr uint32_t kStabilizeTime     = 5 * 1000;
static constexpr uint16_t kTestPort          = 12345;
static constexpr uint16_t kAltPort           = 12346;
static const char         kOmrPrefix[]       = "fd00:abcd:1234::/64";
static const char         kInfraServerAddr[] = "fd00:5678::1";
static const char         kInfraClientAddr[] = "fd00:5678::2";
static const char         kLoopbackAddr[]    = "::1";

static std::vector<uint8_t> MakePattern(size_t aLength, uint8_t aSeed)
{
    std::vector<uint8_t> data(aLength);

    for (size_t i = 0; i < aLength; i++)
    {
        data[i] = static_cast<uint8_t>((i * 31u + aSeed) & 0xffu);
    }

    return data;
}

static OwnedPtr<Message> MakeMessage(Node &aNode, const uint8_t *aBytes, uint16_t aLength)
{
    OwnedPtr<Message> message;

    SuccessOrQuit(aNode.Get<MessagePool>().Allocate(Message::kTypeOther, message));
    SuccessOrQuit(message->AppendBytes(aBytes, aLength));

    return message;
}

static OwnedPtr<Message> MakeMessage(Node &aNode, const std::vector<uint8_t> &aBytes)
{
    return MakeMessage(aNode, aBytes.data(), static_cast<uint16_t>(aBytes.size()));
}

static uint16_t GetAllocatedBufferCount(Node &aNode)
{
    aNode.Get<MessagePool>().ResetMaxUsedBufferCount();

    return aNode.Get<MessagePool>().GetMaxUsedBufferCount();
}

static void RecordInitialAllocatedBuffers(Node &aNode, uint16_t &aAllocatedBuffers)
{
    aAllocatedBuffers = GetAllocatedBufferCount(aNode);
}

static void VerifyAllocatedBuffers(Node &aNode, uint16_t aExpectedAllocatedBuffers)
{
    VerifyOrQuit(GetAllocatedBufferCount(aNode) == aExpectedAllocatedBuffers);
}

class TestConnection : public Connection
{
public:
    enum ReentrantAction : uint8_t
    {
        kActionNone,
        kActionAbortOnReceive,
        kActionCloseOnReceive,
        kActionAbortOnSendDone,
        kActionReconnectOnDisconnect,
        kActionDirectSendAndUnpausePeerOnConnected,
    };

    explicit TestConnection(Instance &aInstance)
        : Connection(aInstance, HandleEvent, HandleDelete)
        , mConnectedCount(0)
        , mDisconnectedCount(0)
        , mSendDoneCount(0)
        , mReceiveCount(0)
        , mDeleteCount(0)
        , mLastDisconnectReason(Ip6::PlatTcp::kDisconnectReasonClosed)
        , mIncrementalParseChunk(0)
        , mKeepRxMessage(false)
        , mAction(kActionNone)
        , mPeerNodeToUnpause(nullptr)
    {
    }

    void ResetStats(void)
    {
        mConnectedCount       = 0;
        mDisconnectedCount    = 0;
        mSendDoneCount        = 0;
        mReceiveCount         = 0;
        mDeleteCount          = 0;
        mLastDisconnectReason = Ip6::PlatTcp::kDisconnectReasonClosed;
        mReceivedData.clear();
        mIncrementalParseChunk = 0;
        mKeepRxMessage         = false;
        mAction                = kActionNone;
        mReconnectPeer.Clear();
        mPeerNodeToUnpause = nullptr;
        mDirectSendData.clear();
    }

    void DrainRxMessage(void)
    {
        const Message *rxMessage = GetRxMessage();
        uint16_t       length;

        VerifyOrExit(rxMessage != nullptr);
        length = rxMessage->GetLength();

        if (length > 0)
        {
            size_t oldSize = mReceivedData.size();

            mReceivedData.resize(oldSize + length);
            VerifyOrQuit(rxMessage->ReadBytes(0, &mReceivedData[oldSize], length) == length);
            RemoveParsedLengthFromRxMessage(length);
        }

    exit:
        return;
    }

    uint32_t             mConnectedCount;
    uint32_t             mDisconnectedCount;
    uint32_t             mSendDoneCount;
    uint32_t             mReceiveCount;
    uint32_t             mDeleteCount;
    DisconnectReason     mLastDisconnectReason;
    std::vector<uint8_t> mReceivedData;
    uint16_t             mIncrementalParseChunk;
    bool                 mKeepRxMessage;
    ReentrantAction      mAction;
    SockAddr             mReconnectPeer;
    Node                *mPeerNodeToUnpause;
    std::vector<uint8_t> mDirectSendData;

private:
    static void HandleEvent(Connection &aConnection, Event aEvent)
    {
        static_cast<TestConnection &>(aConnection).HandleEvent(aEvent);
    }

    static void HandleDelete(Connection &aConnection) { static_cast<TestConnection &>(aConnection).mDeleteCount++; }

    void HandleEvent(Event aEvent)
    {
        switch (aEvent)
        {
        case kEventConnected:
            mConnectedCount++;

            if (mAction == kActionDirectSendAndUnpausePeerOnConnected)
            {
                mAction = kActionNone;
                VerifyOrQuit(otPlatTcpSend(this, mDirectSendData.data(),
                                           static_cast<uint16_t>(mDirectSendData.size())) == mDirectSendData.size());
                VerifyOrQuit(mPeerNodeToUnpause != nullptr);
                mPeerNodeToUnpause->mTcp.SetRxPaused(false);
            }
            break;

        case kEventDisconnected:
            mDisconnectedCount++;
            mLastDisconnectReason = GetDisconnectReason();

            if (mAction == kActionReconnectOnDisconnect)
            {
                mAction = kActionNone;
                SuccessOrQuit(Connect(mReconnectPeer));
            }
            break;

        case kEventSendDone:
            mSendDoneCount++;

            if (mAction == kActionAbortOnSendDone)
            {
                mAction = kActionNone;
                Abort();
            }
            break;

        case kEventReceive:
            mReceiveCount++;

            if (!mKeepRxMessage)
            {
                const Message *rxMessage = GetRxMessage();

                VerifyOrQuit(rxMessage != nullptr);

                if (mIncrementalParseChunk > 0)
                {
                    while (rxMessage->GetLength() >= mIncrementalParseChunk)
                    {
                        size_t oldSize = mReceivedData.size();

                        mReceivedData.resize(oldSize + mIncrementalParseChunk);
                        VerifyOrQuit(rxMessage->ReadBytes(0, &mReceivedData[oldSize], mIncrementalParseChunk) ==
                                     mIncrementalParseChunk);
                        RemoveParsedLengthFromRxMessage(mIncrementalParseChunk);
                    }
                }
                else
                {
                    DrainRxMessage();
                }
            }

            if (mAction == kActionAbortOnReceive)
            {
                mAction = kActionNone;
                Abort();
            }
            else if (mAction == kActionCloseOnReceive)
            {
                mAction = kActionNone;
                Close();
            }
            break;
        }
    }
};

class TestListener : public Listener
{
public:
    explicit TestListener(Instance &aInstance)
        : Listener(aInstance, HandleAccept, HandleDelete)
        , mAcceptConn(nullptr)
        , mAbortOnAccept(nullptr)
        , mDisableOnAccept(false)
        , mAcceptCount(0)
        , mDeleteCount(0)
    {
    }

    Connection *mAcceptConn;
    Connection *mAbortOnAccept;
    bool        mDisableOnAccept;
    uint32_t    mAcceptCount;
    uint32_t    mDeleteCount;
    SockAddr    mLastPeerSockAddr;

private:
    static Connection *HandleAccept(Listener &aListener, const SockAddr &aPeerSockAddr)
    {
        return static_cast<TestListener &>(aListener).HandleAccept(aPeerSockAddr);
    }

    static void HandleDelete(Listener &aListener) { static_cast<TestListener &>(aListener).mDeleteCount++; }

    Connection *HandleAccept(const SockAddr &aPeerSockAddr)
    {
        Connection *conn = mAcceptConn;

        mAcceptCount++;
        mLastPeerSockAddr = aPeerSockAddr;

        if (mDisableOnAccept)
        {
            mDisableOnAccept = false;
            Disable();
        }

        if (mAbortOnAccept != nullptr)
        {
            Connection *toAbort = mAbortOnAccept;

            mAbortOnAccept = nullptr;
            toAbort->Abort();
        }

        return conn;
    }
};

static void AddInfraAddress(Node &aNode, const char *aAddrStr, Ip6::Address &aOutAddr)
{
    SuccessOrQuit(aOutAddr.FromString(aAddrStr));
    aNode.mInfraIf.AddAddress(aOutAddr);
}

static void TestListenerAndRefusal(void)
{
    Core           nexus;
    Node          &server = nexus.CreateNode();
    Node          &client = nexus.CreateNode();
    TestListener   listener1(server);
    TestListener   listener2(server);
    TestListener   listener3(server);
    TestConnection serverConn(server);
    TestConnection clientConn(client);
    TestConnection clientConn2(client);
    TestConnection loopbackServerConn(server);
    TestConnection loopbackClientConn(server);
    Ip6::Address   serverAddr;
    Ip6::Address   altAddr;
    Ip6::Address   clientAddr;
    Ip6::Address   loopbackAddr;
    SockAddr       sockAddr;
    SockAddr       peerAddr;
    uint16_t       serverAllocBufs;
    uint16_t       clientAllocBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestListenerAndRefusal");

    nexus.AdvanceTime(0);

    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(server, "fd00:5678::10", altAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);
    SuccessOrQuit(loopbackAddr.FromString(kLoopbackAddr));

    RecordInitialAllocatedBuffers(server, serverAllocBufs);
    RecordInitialAllocatedBuffers(client, clientAllocBufs);

    sockAddr.Clear();
    VerifyOrQuit(listener1.Enable(sockAddr) == kErrorFailed);
    nexus.AdvanceTime(0);
    VerifyOrQuit(listener1.GetState() == Listener::kStateUnused);
    VerifyOrQuit(listener1.mDeleteCount == 1);

    sockAddr.Clear();
    sockAddr.SetPort(kTestPort);
    SuccessOrQuit(listener1.Enable(sockAddr));
    VerifyOrQuit(listener1.GetState() == Listener::kStateEnabled);

    VerifyOrQuit(listener2.Enable(sockAddr) == kErrorAlready);

    sockAddr.SetAddress(serverAddr);
    VerifyOrQuit(listener2.Enable(sockAddr) == kErrorAlready);

    sockAddr.Clear();
    sockAddr.SetPort(kTestPort);
    sockAddr.SetIfIndex(kInfraIfIndex);
    VerifyOrQuit(listener2.Enable(sockAddr) == kErrorAlready);

    sockAddr.Clear();
    sockAddr.SetPort(kAltPort);
    SuccessOrQuit(listener2.Enable(sockAddr));

    listener1.Disable();
    nexus.AdvanceTime(0);
    VerifyOrQuit(listener1.GetState() == Listener::kStateUnused);
    VerifyOrQuit(listener1.mDeleteCount == 2);

    sockAddr.Clear();
    sockAddr.SetAddress(serverAddr);
    sockAddr.SetPort(kTestPort);
    sockAddr.SetIfIndex(kInfraIfIndex);
    SuccessOrQuit(listener1.Enable(sockAddr));

    sockAddr.Clear();
    sockAddr.SetAddress(altAddr);
    sockAddr.SetPort(kTestPort);
    sockAddr.SetIfIndex(kInfraIfIndex);
    SuccessOrQuit(listener3.Enable(sockAddr));

    listener3.Disable();
    nexus.AdvanceTime(0);
    sockAddr.Clear();
    sockAddr.SetAddress(serverAddr);
    sockAddr.SetPort(kTestPort);
    sockAddr.SetIfIndex(kInfraIfIndex + 1);
    SuccessOrQuit(listener3.Enable(sockAddr));

    peerAddr.Clear();
    peerAddr.SetAddress(serverAddr);
    VerifyOrQuit(clientConn.Connect(peerAddr) == kErrorFailed);
    nexus.AdvanceTime(0);
    VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);
    VerifyOrQuit(clientConn.mDeleteCount == 1);

    clientConn.ResetStats();
    peerAddr.Clear();
    peerAddr.SetPort(kTestPort);
    SuccessOrQuit(clientConn.Connect(peerAddr));
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.mConnectedCount == 0);
    VerifyOrQuit(clientConn.mDisconnectedCount == 1);
    VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonRefused);
    VerifyOrQuit(clientConn.mDeleteCount == 1);

    clientConn.ResetStats();
    peerAddr.Clear();
    SuccessOrQuit(peerAddr.GetAddress().FromString("ff02::1"));
    peerAddr.SetPort(kTestPort);
    SuccessOrQuit(clientConn.Connect(peerAddr));
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.mConnectedCount == 0);
    VerifyOrQuit(clientConn.mDisconnectedCount == 1);
    VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonRefused);
    VerifyOrQuit(clientConn.mDeleteCount == 1);

    clientConn.ResetStats();
    peerAddr.Clear();
    peerAddr.SetAddress(serverAddr);
    peerAddr.SetPort(kTestPort + 100);
    SuccessOrQuit(clientConn.Connect(peerAddr));
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.mConnectedCount == 0);
    VerifyOrQuit(clientConn.mDisconnectedCount == 1);
    VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonRefused);
    VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);
    VerifyOrQuit(clientConn.mDeleteCount == 1);

    clientConn.ResetStats();
    peerAddr.Clear();
    peerAddr.SetAddress(serverAddr);
    peerAddr.SetPort(kTestPort);
    peerAddr.SetIfIndex(kInfraIfIndex + 5);
    SuccessOrQuit(clientConn.Connect(peerAddr));
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.mDisconnectedCount == 1);
    VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonRefused);
    VerifyOrQuit(clientConn.mDeleteCount == 1);

    clientConn.ResetStats();
    listener1.mAcceptConn = nullptr;
    peerAddr.Clear();
    peerAddr.SetAddress(serverAddr);
    peerAddr.SetPort(kTestPort);
    peerAddr.SetIfIndex(kInfraIfIndex);
    SuccessOrQuit(clientConn.Connect(peerAddr));
    nexus.AdvanceTime(10);
    VerifyOrQuit(listener1.mAcceptCount == 1);
    VerifyOrQuit(clientConn.mConnectedCount == 0);
    VerifyOrQuit(clientConn.mDisconnectedCount == 1);
    VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonRefused);

    clientConn.ResetStats();
    listener1.mAcceptConn = &serverConn;
    SuccessOrQuit(clientConn.Connect(peerAddr));
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.mConnectedCount == 1);
    VerifyOrQuit(serverConn.mConnectedCount == 1);

    SuccessOrQuit(clientConn2.Connect(peerAddr));
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn2.mConnectedCount == 0);
    VerifyOrQuit(clientConn2.mDisconnectedCount == 1);
    VerifyOrQuit(clientConn2.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonRefused);
    VerifyOrQuit(serverConn.GetState() == Connection::kStateConnected);
    VerifyOrQuit(clientConn.GetState() == Connection::kStateConnected);

    clientConn.Close();
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);
    VerifyOrQuit(serverConn.GetState() == Connection::kStateUnused);

    listener2.mAcceptConn = &loopbackServerConn;
    peerAddr.Clear();
    peerAddr.SetAddress(loopbackAddr);
    peerAddr.SetPort(kAltPort);
    SuccessOrQuit(loopbackClientConn.Connect(peerAddr));
    nexus.AdvanceTime(10);
    VerifyOrQuit(loopbackClientConn.mConnectedCount == 1);
    VerifyOrQuit(loopbackServerConn.mConnectedCount == 1);
    VerifyOrQuit(listener2.mLastPeerSockAddr.GetAddress() == loopbackAddr);
    VerifyOrQuit(listener2.mLastPeerSockAddr.GetPort() != 0);

    {
        std::vector<uint8_t> payload = MakePattern(128, 0x11);

        SuccessOrQuit(loopbackClientConn.Send(MakeMessage(server, payload)));
        nexus.AdvanceTime(10);
        VerifyOrQuit(loopbackClientConn.mSendDoneCount == 1);
        VerifyOrQuit(loopbackServerConn.mReceivedData == payload);
    }

    loopbackClientConn.Close();
    nexus.AdvanceTime(10);
    VerifyOrQuit(loopbackClientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);
    VerifyOrQuit(loopbackServerConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);

    listener1.Disable();
    listener2.Disable();
    listener3.Disable();
    nexus.AdvanceTime(0);

    VerifyAllocatedBuffers(server, serverAllocBufs);
    VerifyAllocatedBuffers(client, clientAllocBufs);
}

static void VerifyStreamingExchange(Core               &aNexus,
                                    Node               &aServer,
                                    Node               &aClient,
                                    const Ip6::Address &aDestAddr,
                                    uint16_t            aDestPort,
                                    uint32_t            aIfIndex,
                                    const SockAddr     *aBindLocalAddr)
{
    TestListener         listener(aServer);
    TestConnection       serverConn(aServer);
    TestConnection       clientConn(aClient);
    SockAddr             listenAddr;
    SockAddr             peerAddr;
    std::vector<uint8_t> clientToServer1 = MakePattern(2100, 0x23);
    std::vector<uint8_t> clientToServer2 = MakePattern(1900, 0x77);
    std::vector<uint8_t> expectedAtServer;
    std::vector<uint8_t> serverToClient = MakePattern(3300, 0xa5);

    expectedAtServer.insert(expectedAtServer.end(), clientToServer1.begin(), clientToServer1.end());
    expectedAtServer.insert(expectedAtServer.end(), clientToServer2.begin(), clientToServer2.end());

    listenAddr.Clear();
    listenAddr.SetAddress(aDestAddr);
    listenAddr.SetPort(aDestPort);
    listenAddr.SetIfIndex(aIfIndex);
    listener.mAcceptConn = &serverConn;
    SuccessOrQuit(listener.Enable(listenAddr));

    serverConn.mIncrementalParseChunk = 257;

    peerAddr.Clear();
    peerAddr.SetAddress(aDestAddr);
    peerAddr.SetPort(aDestPort);
    peerAddr.SetIfIndex(aIfIndex);

    if (aBindLocalAddr != nullptr)
    {
        SuccessOrQuit(clientConn.BindAndConnect(*aBindLocalAddr, peerAddr));
    }
    else
    {
        SuccessOrQuit(clientConn.Connect(peerAddr));
    }

    aNexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.mConnectedCount == 1);
    VerifyOrQuit(serverConn.mConnectedCount == 1);
    VerifyOrQuit(listener.mAcceptCount == 1);
    VerifyOrQuit(listener.mLastPeerSockAddr.GetPort() != 0);
    VerifyOrQuit(!listener.mLastPeerSockAddr.GetAddress().IsUnspecified());

    if (aBindLocalAddr != nullptr)
    {
        if (aBindLocalAddr->GetPort() != 0)
        {
            VerifyOrQuit(listener.mLastPeerSockAddr.GetPort() == aBindLocalAddr->GetPort());
        }

        if (!aBindLocalAddr->GetAddress().IsUnspecified())
        {
            VerifyOrQuit(listener.mLastPeerSockAddr.GetAddress() == aBindLocalAddr->GetAddress());
        }
    }

    SuccessOrQuit(clientConn.Send(MakeMessage(aClient, clientToServer1)));
    SuccessOrQuit(clientConn.Send(MakeMessage(aClient, clientToServer2)));
    SuccessOrQuit(serverConn.Send(MakeMessage(aServer, serverToClient)));

    aNexus.AdvanceTime(20);

    VerifyOrQuit(clientConn.mSendDoneCount == 1);
    VerifyOrQuit(serverConn.mSendDoneCount == 1);
    VerifyOrQuit(serverConn.mReceiveCount >= 2);
    VerifyOrQuit(clientConn.mReceiveCount >= 2);

    serverConn.DrainRxMessage();
    VerifyOrQuit(serverConn.mReceivedData == expectedAtServer);
    VerifyOrQuit(clientConn.mReceivedData == serverToClient);

    serverConn.Close();
    aNexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.mDisconnectedCount == 1);
    VerifyOrQuit(serverConn.mDisconnectedCount == 1);
    VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);
    VerifyOrQuit(serverConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);
    VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);
    VerifyOrQuit(serverConn.GetState() == Connection::kStateUnused);

    listener.Disable();
    aNexus.AdvanceTime(0);
    VerifyOrQuit(listener.GetState() == Listener::kStateUnused);
}

static void TestBidirectionalStreaming(void)
{
    Core         nexus;
    Node        &server = nexus.CreateNode();
    Node        &client = nexus.CreateNode();
    Ip6::Address infraServerAddr;
    Ip6::Address infraClientAddr;
    SockAddr     bindLocalAddr;

    Log("---------------------------------------------------------------------------------------");
    Log("TestBidirectionalStreaming");

    server.SetName("SERVER");
    client.SetName("CLIENT");

    nexus.AdvanceTime(0);
    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelWarn));

#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE && !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    SuccessOrQuit(server.Get<Dns::Multicast::Core>().SetEnabled(true, kInfraIfIndex));
    SuccessOrQuit(client.Get<Dns::Multicast::Core>().SetEnabled(true, kInfraIfIndex));
#endif

    AllowLinkBetween(server, client);

    server.Form();
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(server.Get<Mle::Mle>().IsLeader());

    client.Join(server);
    nexus.AdvanceTime(kJoinTime);
    VerifyOrQuit(client.Get<Mle::Mle>().IsRouter() || client.Get<Mle::Mle>().IsChild());

    {
        NetworkData::OnMeshPrefixConfig config;

        config.Clear();
        SuccessOrQuit(config.GetPrefix().FromString(kOmrPrefix));
        config.mPreferred = true;
        config.mSlaac     = true;
        config.mOnMesh    = true;
        config.mStable    = true;
        SuccessOrQuit(server.Get<NetworkData::Local>().AddOnMeshPrefix(config));
        server.Get<NetworkData::Notifier>().HandleServerDataUpdated();
        nexus.AdvanceTime(kStabilizeTime);
    }

    AddInfraAddress(server, kInfraServerAddr, infraServerAddr);
    AddInfraAddress(client, kInfraClientAddr, infraClientAddr);

    VerifyStreamingExchange(nexus, server, client, server.Get<Mle::Mle>().GetMeshLocalEid(), kTestPort, 0, nullptr);
    VerifyStreamingExchange(nexus, server, client, server.FindMatchingAddress(kOmrPrefix), kTestPort, 0, nullptr);
    VerifyStreamingExchange(nexus, server, client, server.mInfraIf.GetLinkLocalAddress(), kTestPort, kInfraIfIndex,
                            nullptr);

    bindLocalAddr.Clear();
    bindLocalAddr.SetAddress(infraClientAddr);
    bindLocalAddr.SetPort(54321);
    VerifyStreamingExchange(nexus, server, client, infraServerAddr, kTestPort, 0, &bindLocalAddr);
}

static void TestBackpressureFlowControl(void)
{
    static constexpr uint16_t kSmallCap = 64;

    Core                 nexus;
    Node                &server = nexus.CreateNode();
    Node                &client = nexus.CreateNode();
    TestListener         listener(server);
    TestConnection       serverConn(server);
    TestConnection       clientConn(client);
    Ip6::Address         serverAddr;
    Ip6::Address         clientAddr;
    SockAddr             sockAddr;
    std::vector<uint8_t> payloadA = MakePattern(500, 0x33);
    std::vector<uint8_t> payloadB = MakePattern(1000, 0x66);
    std::vector<uint8_t> payloadC = MakePattern(900, 0x99);
    uint8_t              probe[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint16_t             serverAllocBufs;
    uint16_t             clientAllocBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestBackpressureFlowControl");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);

    RecordInitialAllocatedBuffers(server, serverAllocBufs);
    RecordInitialAllocatedBuffers(client, clientAllocBufs);

    sockAddr.Clear();
    sockAddr.SetAddress(serverAddr);
    sockAddr.SetPort(kTestPort);
    listener.mAcceptConn = &serverConn;
    SuccessOrQuit(listener.Enable(sockAddr));

    SuccessOrQuit(clientConn.Connect(sockAddr));
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.mConnectedCount == 1);
    VerifyOrQuit(serverConn.mConnectedCount == 1);

    client.mTcp.SetMaxTxBufferSize(kSmallCap);
    VerifyOrQuit(client.mTcp.GetMaxTxBufferSize() == kSmallCap);
    server.mTcp.SetRxPaused(true);
    VerifyOrQuit(server.mTcp.IsRxPaused());

    SuccessOrQuit(clientConn.Send(MakeMessage(client, payloadA)));
    nexus.AdvanceTime(10);

    VerifyOrQuit(clientConn.IsTxPending());
    VerifyOrQuit(clientConn.mSendDoneCount == 0);
    VerifyOrQuit(serverConn.mReceivedData.empty());
    VerifyOrQuit(otPlatTcpSend(&clientConn, probe, sizeof(probe)) == 0);

    client.mTcp.SetMaxTxBufferSize(kSmallCap * 2);
    VerifyOrQuit(client.mTcp.GetMaxTxBufferSize() == kSmallCap * 2);
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.IsTxPending());
    VerifyOrQuit(clientConn.mSendDoneCount == 0);
    VerifyOrQuit(serverConn.mReceivedData.empty());
    VerifyOrQuit(otPlatTcpSend(&clientConn, probe, sizeof(probe)) == 0);

    server.mTcp.SetRxPaused(false);
    VerifyOrQuit(!server.mTcp.IsRxPaused());
    nexus.AdvanceTime(10);

    VerifyOrQuit(!clientConn.IsTxPending());
    VerifyOrQuit(clientConn.mSendDoneCount == 1);
    VerifyOrQuit(serverConn.mReceiveCount >= (payloadA.size() / (kSmallCap * 2)));
    VerifyOrQuit(serverConn.mReceivedData == payloadA);

    serverConn.mReceivedData.clear();
    clientConn.mReceivedData.clear();
    clientConn.mSendDoneCount = 0;
    serverConn.mSendDoneCount = 0;
    clientConn.mReceiveCount  = 0;
    serverConn.mReceiveCount  = 0;

    client.mTcp.SetMaxTxBufferSize(37);
    server.mTcp.SetMaxTxBufferSize(53);

    SuccessOrQuit(clientConn.Send(MakeMessage(client, payloadB)));
    SuccessOrQuit(serverConn.Send(MakeMessage(server, payloadC)));
    nexus.AdvanceTime(20);

    VerifyOrQuit(clientConn.mSendDoneCount == 1);
    VerifyOrQuit(serverConn.mSendDoneCount == 1);
    VerifyOrQuit(serverConn.mReceivedData == payloadB);
    VerifyOrQuit(clientConn.mReceivedData == payloadC);
    VerifyOrQuit(serverConn.mReceiveCount >= 20);
    VerifyOrQuit(clientConn.mReceiveCount >= 15);

    client.mTcp.SetMaxTxBufferSize(0);
    VerifyOrQuit(client.mTcp.GetMaxTxBufferSize() == Tcp::kDefaultMaxTxBufferSize);

    clientConn.Close();
    listener.Disable();
    nexus.AdvanceTime(10);

    VerifyAllocatedBuffers(server, serverAllocBufs);
    VerifyAllocatedBuffers(client, clientAllocBufs);
}

static void TestGracefulCloseAndDrain(void)
{
    Core           nexus;
    Node          &server = nexus.CreateNode();
    Node          &client = nexus.CreateNode();
    TestListener   listener(server);
    TestConnection serverConn(server);
    TestConnection clientConn(client);
    Ip6::Address   serverAddr;
    Ip6::Address   clientAddr;
    SockAddr       sockAddr;
    uint16_t       serverAllocBufs;
    uint16_t       clientAllocBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestGracefulCloseAndDrain");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);

    RecordInitialAllocatedBuffers(server, serverAllocBufs);
    RecordInitialAllocatedBuffers(client, clientAllocBufs);

    sockAddr.Clear();
    sockAddr.SetAddress(serverAddr);
    sockAddr.SetPort(kTestPort);
    listener.mAcceptConn = &serverConn;
    SuccessOrQuit(listener.Enable(sockAddr));

    // Case 1: Close while core mTxQueue + platform TX buffer both hold pending data.
    {
        std::vector<uint8_t> payload = MakePattern(300, 0x41);

        SuccessOrQuit(clientConn.Connect(sockAddr));
        nexus.AdvanceTime(10);
        VerifyOrQuit(clientConn.mConnectedCount == 1);
        VerifyOrQuit(serverConn.mConnectedCount == 1);

        client.mTcp.SetMaxTxBufferSize(64);
        server.mTcp.SetRxPaused(true);

        SuccessOrQuit(clientConn.Send(MakeMessage(client, payload)));
        nexus.AdvanceTime(10);
        VerifyOrQuit(clientConn.IsTxPending());

        clientConn.Close();
        VerifyOrQuit(clientConn.GetState() == Connection::kStateToClose);
        nexus.AdvanceTime(10);
        VerifyOrQuit(clientConn.mDisconnectedCount == 0);
        VerifyOrQuit(serverConn.mDisconnectedCount == 0);

        server.mTcp.SetRxPaused(false);
        nexus.AdvanceTime(10);

        VerifyOrQuit(clientConn.mSendDoneCount == 1);
        VerifyOrQuit(serverConn.mReceivedData == payload);
        VerifyOrQuit(clientConn.mDisconnectedCount == 1);
        VerifyOrQuit(serverConn.mDisconnectedCount == 1);
        VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);
        VerifyOrQuit(serverConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);
        VerifyOrQuit(clientConn.mDeleteCount == 1);
        VerifyOrQuit(serverConn.mDeleteCount == 1);
    }

    // Case 2: Close after SendDone while bytes remain buffered in platform TX buffer.
    {
        std::vector<uint8_t> payload = MakePattern(48, 0x52);

        clientConn.ResetStats();
        serverConn.ResetStats();
        client.mTcp.SetMaxTxBufferSize(128);

        SuccessOrQuit(clientConn.Connect(sockAddr));
        nexus.AdvanceTime(10);

        server.mTcp.SetRxPaused(true);
        SuccessOrQuit(clientConn.Send(MakeMessage(client, payload)));
        nexus.AdvanceTime(10);
        VerifyOrQuit(clientConn.mSendDoneCount == 1);
        VerifyOrQuit(serverConn.mReceivedData.empty());

        clientConn.Close();
        VerifyOrQuit(clientConn.GetState() == Connection::kStateClosing);
        nexus.AdvanceTime(10);
        VerifyOrQuit(clientConn.mDisconnectedCount == 0);
        VerifyOrQuit(serverConn.mDisconnectedCount == 0);

        server.mTcp.SetRxPaused(false);
        nexus.AdvanceTime(10);

        VerifyOrQuit(serverConn.mReceivedData == payload);
        VerifyOrQuit(clientConn.mDisconnectedCount == 1);
        VerifyOrQuit(serverConn.mDisconnectedCount == 1);
        VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);
        VerifyOrQuit(serverConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);
    }

    // Case 3: Simultaneous close with multi-chunk pending TX data in both directions.
    {
        std::vector<uint8_t> clientData = MakePattern(2200, 0x63);
        std::vector<uint8_t> serverData = MakePattern(2400, 0x74);

        clientConn.ResetStats();
        serverConn.ResetStats();
        client.mTcp.SetMaxTxBufferSize(0);
        server.mTcp.SetMaxTxBufferSize(0);

        SuccessOrQuit(clientConn.Connect(sockAddr));
        nexus.AdvanceTime(10);

        SuccessOrQuit(clientConn.Send(MakeMessage(client, clientData)));
        SuccessOrQuit(serverConn.Send(MakeMessage(server, serverData)));
        clientConn.Close();
        serverConn.Close();
        nexus.AdvanceTime(20);

        VerifyOrQuit(serverConn.mReceivedData == clientData);
        VerifyOrQuit(clientConn.mReceivedData == serverData);
        VerifyOrQuit(clientConn.mDisconnectedCount == 1);
        VerifyOrQuit(serverConn.mDisconnectedCount == 1);
        VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);
        VerifyOrQuit(serverConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);
    }

    // Case 4: Close while still connecting cancels pending accept on listener.
    {
        uint32_t prevAcceptCount = listener.mAcceptCount;

        clientConn.ResetStats();
        SuccessOrQuit(clientConn.Connect(sockAddr));
        VerifyOrQuit(clientConn.GetState() == Connection::kStateConnecting);
        clientConn.Close();
        nexus.AdvanceTime(10);

        VerifyOrQuit(listener.mAcceptCount == prevAcceptCount);
        VerifyOrQuit(clientConn.mConnectedCount == 0);
        VerifyOrQuit(clientConn.mDisconnectedCount == 1);
        VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);
        VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);
    }

    listener.Disable();
    nexus.AdvanceTime(0);

    VerifyAllocatedBuffers(server, serverAllocBufs);
    VerifyAllocatedBuffers(client, clientAllocBufs);
}

static void TestAbortAndReset(void)
{
    Core                 nexus;
    Node                &server = nexus.CreateNode();
    Node                &client = nexus.CreateNode();
    TestListener         listener(server);
    TestConnection       serverConn(server);
    TestConnection       clientConn(client);
    Ip6::Address         serverAddr;
    Ip6::Address         clientAddr;
    SockAddr             sockAddr;
    std::vector<uint8_t> discardedData = MakePattern(200, 0x81);
    std::vector<uint8_t> keptRxData    = MakePattern(120, 0x92);
    uint16_t             serverAllocBufs;
    uint16_t             clientAllocBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestAbortAndReset");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);

    RecordInitialAllocatedBuffers(server, serverAllocBufs);
    RecordInitialAllocatedBuffers(client, clientAllocBufs);

    sockAddr.Clear();
    sockAddr.SetAddress(serverAddr);
    sockAddr.SetPort(kTestPort);
    listener.mAcceptConn = &serverConn;
    SuccessOrQuit(listener.Enable(sockAddr));

    SuccessOrQuit(clientConn.Connect(sockAddr));
    nexus.AdvanceTime(10);

    clientConn.mKeepRxMessage = true;
    SuccessOrQuit(serverConn.Send(MakeMessage(server, keptRxData)));
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.GetRxMessage() != nullptr);

    client.mTcp.SetMaxTxBufferSize(64);
    server.mTcp.SetRxPaused(true);
    SuccessOrQuit(clientConn.Send(MakeMessage(client, discardedData)));
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.IsTxPending());

    clientConn.Abort();
    VerifyOrQuit(clientConn.GetState() == Connection::kStateDisconnected);
    VerifyOrQuit(clientConn.GetDisconnectReason() == Ip6::PlatTcp::kDisconnectReasonAbort);

    server.mTcp.SetRxPaused(false);
    nexus.AdvanceTime(10);

    VerifyOrQuit(clientConn.mDisconnectedCount == 0);
    VerifyOrQuit(clientConn.mSendDoneCount == 0);
    VerifyOrQuit(clientConn.mDeleteCount == 1);
    VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);
    VerifyOrQuit(clientConn.GetRxMessage() == nullptr);

    VerifyOrQuit(serverConn.mReceivedData.empty());
    VerifyOrQuit(serverConn.mDisconnectedCount == 1);
    VerifyOrQuit(serverConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonReset);
    VerifyOrQuit(serverConn.mDeleteCount == 1);
    VerifyOrQuit(serverConn.GetState() == Connection::kStateUnused);

    listener.Disable();
    nexus.AdvanceTime(0);

    VerifyAllocatedBuffers(server, serverAllocBufs);
    VerifyAllocatedBuffers(client, clientAllocBufs);
}

static void TestReentrantCallbacks(void)
{
    Core           nexus;
    Node          &server = nexus.CreateNode();
    Node          &client = nexus.CreateNode();
    TestListener   listener(server);
    TestConnection serverConn(server);
    TestConnection clientConn(client);
    TestConnection loopbackServerConn(server);
    TestConnection loopbackClientConn(server);
    Ip6::Address   serverAddr;
    Ip6::Address   clientAddr;
    Ip6::Address   loopbackAddr;
    SockAddr       sockAddr;
    SockAddr       loopbackSockAddr;
    uint16_t       serverAllocBufs;
    uint16_t       clientAllocBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestReentrantCallbacks");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);
    SuccessOrQuit(loopbackAddr.FromString(kLoopbackAddr));

    RecordInitialAllocatedBuffers(server, serverAllocBufs);
    RecordInitialAllocatedBuffers(client, clientAllocBufs);

    sockAddr.Clear();
    sockAddr.SetAddress(serverAddr);
    sockAddr.SetPort(kTestPort);

    // 1. Reentrant Abort() inside kEventReceive with multiple chunks in flight.
    listener.mAcceptConn = &serverConn;
    SuccessOrQuit(listener.Enable(sockAddr));
    SuccessOrQuit(clientConn.Connect(sockAddr));
    nexus.AdvanceTime(10);

    serverConn.mAction = TestConnection::kActionAbortOnReceive;
    SuccessOrQuit(clientConn.Send(MakeMessage(client, MakePattern(3500, 0x12))));
    nexus.AdvanceTime(10);

    VerifyOrQuit(serverConn.mReceiveCount == 1);
    VerifyOrQuit(serverConn.mDisconnectedCount == 0);
    VerifyOrQuit(serverConn.GetState() == Connection::kStateUnused);
    VerifyOrQuit(clientConn.mDisconnectedCount == 1);
    VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonReset);
    VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);

    // 2. Reentrant Close() inside kEventReceive with multiple chunks in flight.
    serverConn.ResetStats();
    clientConn.ResetStats();
    SuccessOrQuit(clientConn.Connect(sockAddr));
    nexus.AdvanceTime(10);

    serverConn.mAction = TestConnection::kActionCloseOnReceive;
    SuccessOrQuit(clientConn.Send(MakeMessage(client, MakePattern(3500, 0x34))));
    nexus.AdvanceTime(10);

    VerifyOrQuit(serverConn.mReceiveCount == 1);
    VerifyOrQuit(serverConn.mDisconnectedCount == 1);
    VerifyOrQuit(serverConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);
    VerifyOrQuit(clientConn.mDisconnectedCount == 1);
    VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonClosed);

    // 2b. Peer unpauses RX while still in kStateConnectedPending after server sends directly in kEventConnected.
    {
        std::vector<uint8_t> earlyPayload = MakePattern(42, 0x45);

        serverConn.ResetStats();
        clientConn.ResetStats();
        client.mTcp.SetRxPaused(true);
        serverConn.mAction            = TestConnection::kActionDirectSendAndUnpausePeerOnConnected;
        serverConn.mPeerNodeToUnpause = &client;
        serverConn.mDirectSendData    = earlyPayload;

        SuccessOrQuit(clientConn.Connect(sockAddr));
        nexus.AdvanceTime(10);

        VerifyOrQuit(serverConn.mConnectedCount == 1);
        VerifyOrQuit(clientConn.mConnectedCount == 1);
        VerifyOrQuit(clientConn.mReceiveCount == 1);
        VerifyOrQuit(clientConn.mReceivedData == earlyPayload);

        clientConn.Close();
        nexus.AdvanceTime(10);
    }

    // 3. Reentrant Abort() inside kEventSendDone.
    serverConn.ResetStats();
    clientConn.ResetStats();
    SuccessOrQuit(clientConn.Connect(sockAddr));
    nexus.AdvanceTime(10);

    clientConn.mAction = TestConnection::kActionAbortOnSendDone;
    SuccessOrQuit(clientConn.Send(MakeMessage(client, MakePattern(64, 0x56))));
    nexus.AdvanceTime(10);

    VerifyOrQuit(clientConn.mSendDoneCount == 1);
    VerifyOrQuit(clientConn.mDisconnectedCount == 0);
    VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);
    VerifyOrQuit(serverConn.mDisconnectedCount == 1);
    VerifyOrQuit(serverConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonReset);

    // 4. Reentrant Connect() reusing the same Connection handle inside kEventDisconnected.
    serverConn.ResetStats();
    clientConn.ResetStats();
    SuccessOrQuit(clientConn.Connect(sockAddr));
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.mConnectedCount == 1);

    clientConn.mAction        = TestConnection::kActionReconnectOnDisconnect;
    clientConn.mReconnectPeer = sockAddr;
    serverConn.Close();
    nexus.AdvanceTime(10);

    VerifyOrQuit(clientConn.mDisconnectedCount == 1);
    VerifyOrQuit(clientConn.mConnectedCount == 2);
    VerifyOrQuit(serverConn.mConnectedCount == 2);

    clientConn.Close();
    nexus.AdvanceTime(10);
    VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);
    VerifyOrQuit(serverConn.GetState() == Connection::kStateUnused);

    // 5. Reentrant Listener::Disable() inside AcceptHandler.
    serverConn.ResetStats();
    clientConn.ResetStats();
    listener.mDisableOnAccept = true;
    SuccessOrQuit(clientConn.Connect(sockAddr));
    nexus.AdvanceTime(10);

    VerifyOrQuit(listener.GetState() == Listener::kStateUnused);
    VerifyOrQuit(clientConn.mConnectedCount == 1);
    VerifyOrQuit(serverConn.mConnectedCount == 1);

    clientConn.Close();
    nexus.AdvanceTime(10);

    // 6. Loopback AcceptHandler reentrantly aborting client connection.
    loopbackSockAddr.Clear();
    loopbackSockAddr.SetAddress(loopbackAddr);
    loopbackSockAddr.SetPort(kAltPort);
    listener.mAcceptConn    = &loopbackServerConn;
    listener.mAbortOnAccept = &loopbackClientConn;
    SuccessOrQuit(listener.Enable(loopbackSockAddr));

    SuccessOrQuit(loopbackClientConn.Connect(loopbackSockAddr));
    nexus.AdvanceTime(10);

    VerifyOrQuit(loopbackClientConn.mConnectedCount == 0);
    VerifyOrQuit(loopbackClientConn.mDisconnectedCount == 0);
    VerifyOrQuit(loopbackClientConn.GetState() == Connection::kStateUnused);
    VerifyOrQuit(loopbackServerConn.mConnectedCount == 0);
    VerifyOrQuit(loopbackServerConn.mDisconnectedCount == 1);
    VerifyOrQuit(loopbackServerConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonReset);
    VerifyOrQuit(loopbackServerConn.GetState() == Connection::kStateUnused);

    listener.Disable();
    nexus.AdvanceTime(0);

    VerifyAllocatedBuffers(server, serverAllocBufs);
    VerifyAllocatedBuffers(client, clientAllocBufs);
}

static void TestLifecycleSafety(void)
{
    Core         nexus;
    Node        &server = nexus.CreateNode();
    Node        &client = nexus.CreateNode();
    Ip6::Address serverAddr;
    Ip6::Address clientAddr;
    SockAddr     sockAddr;

    Log("---------------------------------------------------------------------------------------");
    Log("TestLifecycleSafety");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);

    sockAddr.Clear();
    sockAddr.SetAddress(serverAddr);
    sockAddr.SetPort(kTestPort);

    // 1. Abrupt SetNodePowered(false) notifies peer with RESET and suppresses callbacks on powered-off node.
    {
        TestListener   listener(server);
        TestConnection serverConn(server);
        TestConnection clientConn(client);
        TestConnection probeConn(client);
        uint32_t       serverEventsBeforePowerOff;

        listener.mAcceptConn = &serverConn;
        SuccessOrQuit(listener.Enable(sockAddr));
        SuccessOrQuit(clientConn.Connect(sockAddr));
        nexus.AdvanceTime(10);
        VerifyOrQuit(clientConn.mConnectedCount == 1);
        VerifyOrQuit(serverConn.mConnectedCount == 1);

        SuccessOrQuit(clientConn.Send(MakeMessage(client, MakePattern(100, 0x01))));
        serverEventsBeforePowerOff = serverConn.mReceiveCount + serverConn.mDisconnectedCount;

        SuccessOrQuit(nexus.SetNodePowered(server.GetId(), false));
        nexus.AdvanceTime(50);

        VerifyOrQuit((serverConn.mReceiveCount + serverConn.mDisconnectedCount) == serverEventsBeforePowerOff);
        VerifyOrQuit(clientConn.mDisconnectedCount == 1);
        VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonReset);
        VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);

        SuccessOrQuit(probeConn.Connect(sockAddr));
        nexus.AdvanceTime(10);
        VerifyOrQuit(probeConn.mDisconnectedCount == 1);
        VerifyOrQuit(probeConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonRefused);

        {
            TestListener   offListener(server);
            TestConnection offConn(server);

            VerifyOrQuit(offListener.Enable(sockAddr) == kErrorFailed);
            VerifyOrQuit(offConn.Connect(sockAddr) == kErrorFailed);
            // Keep `offListener` and `offConn` alive across `SetNodePowered(true)` so `Node::Reset()` tears them down.
            SuccessOrQuit(nexus.SetNodePowered(server.GetId(), true));
            VerifyOrQuit(offListener.mDeleteCount == 1);
            VerifyOrQuit(offConn.mDeleteCount == 1);
        }

        VerifyOrQuit(listener.mDeleteCount == 1);
        VerifyOrQuit(serverConn.mDeleteCount == 1);
    }

    // 2. Node::Reset() tears down local TCP handles and notifies remote peer with RESET.
    {
        TestListener   listener(server);
        TestConnection serverConn(server);
        TestConnection clientConn(client);

        listener.mAcceptConn = &serverConn;
        SuccessOrQuit(listener.Enable(sockAddr));
        SuccessOrQuit(clientConn.Connect(sockAddr));
        nexus.AdvanceTime(10);
        VerifyOrQuit(clientConn.mConnectedCount == 1);

        server.Reset();
        nexus.AdvanceTime(20);

        VerifyOrQuit(listener.mDeleteCount == 1);
        VerifyOrQuit(serverConn.mDeleteCount == 1);
        VerifyOrQuit(clientConn.mDisconnectedCount == 1);
        VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonReset);
        VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);
    }

    // 3. Core::RemoveNode() cleans up removed node and notifies remote peer with RESET.
    {
        Node          &ephemeral   = nexus.CreateNode();
        uint32_t       ephemeralId = ephemeral.GetId();
        Ip6::Address   ephemeralAddr;
        SockAddr       ephemeralSockAddr;
        TestListener   ephemeralListener(ephemeral);
        TestConnection ephemeralConn(ephemeral);
        TestConnection clientConn(client);

        AddInfraAddress(ephemeral, "fd00:5678::99", ephemeralAddr);
        ephemeralSockAddr.Clear();
        ephemeralSockAddr.SetAddress(ephemeralAddr);
        ephemeralSockAddr.SetPort(kTestPort);

        ephemeralListener.mAcceptConn = &ephemeralConn;
        SuccessOrQuit(ephemeralListener.Enable(ephemeralSockAddr));
        SuccessOrQuit(clientConn.Connect(ephemeralSockAddr));
        nexus.AdvanceTime(10);
        VerifyOrQuit(clientConn.mConnectedCount == 1);
        VerifyOrQuit(ephemeralConn.mConnectedCount == 1);

        SuccessOrQuit(clientConn.Send(MakeMessage(client, MakePattern(128, 0xaa))));
        SuccessOrQuit(nexus.RemoveNode(ephemeralId));

        VerifyOrQuit(ephemeralListener.mDeleteCount == 1);
        VerifyOrQuit(ephemeralConn.mDeleteCount == 1);

        nexus.AdvanceTime(20);
        VerifyOrQuit(ephemeralConn.mReceiveCount == 0);
        VerifyOrQuit(clientConn.mDisconnectedCount == 1);
        VerifyOrQuit(clientConn.mLastDisconnectReason == Ip6::PlatTcp::kDisconnectReasonReset);
        VerifyOrQuit(clientConn.GetState() == Connection::kStateUnused);
    }

    // 4. Core::Reset() cleans up all active listeners/connections and leaves no stale scheduler events.
    {
        TestListener   listener(server);
        TestConnection serverConn(server);
        TestConnection clientConn(client);

        listener.mAcceptConn = &serverConn;
        SuccessOrQuit(listener.Enable(sockAddr));
        SuccessOrQuit(clientConn.Connect(sockAddr));
        nexus.AdvanceTime(10);
        VerifyOrQuit(clientConn.mConnectedCount == 1);

        SuccessOrQuit(clientConn.Send(MakeMessage(client, MakePattern(200, 0xbb))));
        nexus.Reset();

        VerifyOrQuit(listener.mDeleteCount == 1);
        VerifyOrQuit(serverConn.mDeleteCount == 1);
        VerifyOrQuit(clientConn.mDeleteCount == 1);
    }

    SuccessOrQuit(nexus.SetStartTimeUs(1000));

    {
        Node          &freshServer = nexus.CreateNode();
        Node          &freshClient = nexus.CreateNode();
        Ip6::Address   freshServerAddr;
        Ip6::Address   freshClientAddr;
        SockAddr       freshSockAddr;
        TestListener   freshListener(freshServer);
        TestConnection freshServerConn(freshServer);
        TestConnection freshClientConn(freshClient);

        AddInfraAddress(freshServer, kInfraServerAddr, freshServerAddr);
        AddInfraAddress(freshClient, kInfraClientAddr, freshClientAddr);
        freshSockAddr.Clear();
        freshSockAddr.SetAddress(freshServerAddr);
        freshSockAddr.SetPort(kTestPort);

        freshListener.mAcceptConn = &freshServerConn;
        SuccessOrQuit(freshListener.Enable(freshSockAddr));
        SuccessOrQuit(freshClientConn.Connect(freshSockAddr));
        nexus.AdvanceTime(10);

        VerifyOrQuit(freshClientConn.mConnectedCount == 1);
        VerifyOrQuit(freshServerConn.mConnectedCount == 1);

        freshClientConn.Close();
        freshListener.Disable();
        nexus.AdvanceTime(10);
    }
}

#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

} // namespace Nexus
} // namespace ot

int main(void)
{
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    ot::Nexus::TestListenerAndRefusal();
    ot::Nexus::TestBidirectionalStreaming();
    ot::Nexus::TestBackpressureFlowControl();
    ot::Nexus::TestGracefulCloseAndDrain();
    ot::Nexus::TestAbortAndReset();
    ot::Nexus::TestReentrantCallbacks();
    ot::Nexus::TestLifecycleSafety();
#endif

    printf("All tests passed\n");
    return 0;
}
