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

#include <openthread/message.h>
#include <openthread/tcp.h>

#include "net/tcp6_service.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE && (OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0)

using TcpService       = Ip6::TcpService;
using TcpConnection    = TcpService::Connection;
using TcpServer        = TcpService::Server;
using TcpConnectConfig = TcpService::ConnectConfig;
using TcpServerConfig  = TcpService::ServerConfig;
using TcpConnInfo      = TcpService::ConnectionInfo;
using TcpEvent         = TcpService::Event;
using TcpDisconnect    = TcpService::DisconnectReason;
using TcpAcceptAction  = TcpService::AcceptAction;

static constexpr uint16_t kTestPort          = 12345;
static constexpr uint16_t kAltPort           = 12346;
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

static OwnedPtr<Message> MakeTcpMessage(Node &aNode, const uint8_t *aBytes, uint16_t aLength)
{
    OwnedPtr<Message> message;

    SuccessOrQuit(aNode.Get<TcpService>().NewMessage(message));

    if (aLength > 0)
    {
        SuccessOrQuit(message->AppendBytes(aBytes, aLength));
    }

    return message;
}

static OwnedPtr<Message> MakeTcpMessage(Node &aNode, const std::vector<uint8_t> &aBytes)
{
    return MakeTcpMessage(aNode, aBytes.data(), static_cast<uint16_t>(aBytes.size()));
}

static void SendOwnedMessage(TcpConnection &aConn, OwnedPtr<Message> aMessage, uint32_t aFlags = 0)
{
    SuccessOrQuit(aConn.SendMessage(*aMessage, aFlags));
    IgnoreReturnValue(aMessage.Release());
}

static uint16_t GetAllocatedBufferCount(Node &aNode)
{
    aNode.Get<MessagePool>().ResetMaxUsedBufferCount();

    return aNode.Get<MessagePool>().GetMaxUsedBufferCount();
}

static void AddInfraAddress(Node &aNode, const char *aAddrStr, Ip6::Address &aOutAddr)
{
    SuccessOrQuit(aOutAddr.FromString(aAddrStr));
    aNode.mInfraIf.AddAddress(aOutAddr);
}

struct ConnTracker
{
    enum ReentrantAction : uint8_t
    {
        kActionNone,
        kActionCloseOnConnected,
        kActionAbortOnConnected,
        kActionSendMsgOnConnected,
        kActionCloseOnReceive,
        kActionAbortOnReceive,
        kActionCloseOnSendReady,
        kActionAbortOnSendReady,
        kActionCloseOnDisconnected,
        kActionAbortOnDisconnected,
    };

    TcpConnection       *mConn                 = nullptr;
    Node                *mNode                 = nullptr;
    uint32_t             mConnectedCount       = 0;
    uint32_t             mReceiveCount         = 0;
    uint32_t             mPeerClosedCount      = 0;
    uint32_t             mSendReadyCount       = 0;
    uint32_t             mDisconnectedCount    = 0;
    uint32_t             mCallbacksAfterDetach = 0;
    bool                 mDetachedByTest       = false;
    bool                 mKeepRx               = false;
    bool                 mUseByteRead          = false;
    bool                 mReadOnDisconnect     = false;
    uint16_t             mReadChunkSize        = 0;
    TcpDisconnect        mLastReason           = TcpService::kDisconnectReasonNone;
    TcpConnInfo          mLastInfo             = {};
    ReentrantAction      mAction               = kActionNone;
    std::vector<uint8_t> mSendOnConnected;
    std::vector<uint8_t> mReceivedData;

    void Reset(void)
    {
        mConn                 = nullptr;
        mConnectedCount       = 0;
        mReceiveCount         = 0;
        mPeerClosedCount      = 0;
        mSendReadyCount       = 0;
        mDisconnectedCount    = 0;
        mCallbacksAfterDetach = 0;
        mDetachedByTest       = false;
        mKeepRx               = false;
        mUseByteRead          = false;
        mReadOnDisconnect     = false;
        mReadChunkSize        = 0;
        mLastReason           = TcpService::kDisconnectReasonNone;
        mLastInfo.Clear();
        mAction = kActionNone;
        mSendOnConnected.clear();
        mReceivedData.clear();
    }

    void DrainRx(TcpConnection &aConn)
    {
        if (mUseByteRead)
        {
            uint8_t  buf[256];
            uint16_t chunk = (mReadChunkSize > 0) ? Min<uint16_t>(mReadChunkSize, sizeof(buf)) : sizeof(buf);
            uint16_t n;

            while ((n = aConn.Read(buf, chunk)) > 0)
            {
                mReceivedData.insert(mReceivedData.end(), buf, buf + n);
            }
        }
        else
        {
            const Message *rxMsg = aConn.GetRxMessage();

            if (rxMsg != nullptr)
            {
                uint16_t len = rxMsg->GetLength();

                if (len > 0)
                {
                    size_t oldSize = mReceivedData.size();

                    mReceivedData.resize(oldSize + len);
                    VerifyOrQuit(rxMsg->ReadBytes(/* aOffset */ 0, &mReceivedData[oldSize], len) == len);
                    SuccessOrQuit(aConn.ConsumeRx(len));
                }
            }
        }
    }

    static void HandleEvent(otTcpConnection *aConn, otTcpEvent aEvent, void *aContext)
    {
        static_cast<ConnTracker *>(aContext)->OnEvent(AsCoreType(aConn), MapEnum(aEvent));
    }

    void OnEvent(TcpConnection &aConn, TcpEvent aEvent)
    {
        if (mDetachedByTest)
        {
            mCallbacksAfterDetach++;
            return;
        }

        SuccessOrQuit(aConn.GetInfo(mLastInfo));

        switch (aEvent)
        {
        case TcpService::kEventConnected:
            mConnectedCount++;

            if (mAction == kActionCloseOnConnected)
            {
                mAction         = kActionNone;
                mDetachedByTest = true;
                mConn           = nullptr;
                aConn.Close();
            }
            else if (mAction == kActionAbortOnConnected)
            {
                mAction         = kActionNone;
                mDetachedByTest = true;
                mConn           = nullptr;
                aConn.Abort();
            }
            else if (mAction == kActionSendMsgOnConnected)
            {
                mAction = kActionNone;
                VerifyOrQuit(mNode != nullptr);
                SendOwnedMessage(aConn, MakeTcpMessage(*mNode, mSendOnConnected));
            }
            break;

        case TcpService::kEventReceive:
            mReceiveCount++;

            if (!mKeepRx)
            {
                DrainRx(aConn);
            }

            if (mAction == kActionCloseOnReceive)
            {
                mAction         = kActionNone;
                mDetachedByTest = true;
                mConn           = nullptr;
                aConn.Close();
            }
            else if (mAction == kActionAbortOnReceive)
            {
                mAction         = kActionNone;
                mDetachedByTest = true;
                mConn           = nullptr;
                aConn.Abort();
            }
            break;

        case TcpService::kEventPeerClosed:
            mPeerClosedCount++;
            break;

        case TcpService::kEventSendReady:
            mSendReadyCount++;

            if (mAction == kActionCloseOnSendReady)
            {
                mAction         = kActionNone;
                mDetachedByTest = true;
                mConn           = nullptr;
                aConn.Close();
            }
            else if (mAction == kActionAbortOnSendReady)
            {
                mAction         = kActionNone;
                mDetachedByTest = true;
                mConn           = nullptr;
                aConn.Abort();
            }
            break;

        case TcpService::kEventDisconnected:
            mDisconnectedCount++;
            mLastReason = mLastInfo.GetDisconnectReason();

            if (mReadOnDisconnect)
            {
                DrainRx(aConn);
            }

            if (mAction == kActionCloseOnDisconnected)
            {
                mAction = kActionNone;
                aConn.Close();
            }
            else if (mAction == kActionAbortOnDisconnected)
            {
                mAction = kActionNone;
                aConn.Abort();
            }

            mConn = nullptr;
            break;
        }
    }
};

struct ServerTracker
{
    TcpServer                 *mServer      = nullptr;
    TcpAcceptAction            mAction      = TcpService::kAcceptActionAccept;
    ConnTracker               *mNextTracker = nullptr;
    std::vector<ConnTracker *> mTrackers;
    uint32_t                   mAcceptCount        = 0;
    bool                       mStopOnAccept       = false;
    bool                       mCloseConnOnAccept  = false;
    bool                       mAbortConnOnAccept  = false;
    TcpConnection             *mAbortOtherOnAccept = nullptr;
    bool                       mSetNoDelay         = false;
    uint32_t                   mOverrideRxWindow   = 0;
    Ip6::SockAddr              mLastPeer           = {};
    TcpConnInfo                mInfoInAccept       = {};

    static otTcpAcceptAction HandleAccept(otTcpServer      *aServer,
                                          otTcpConnection  *aConn,
                                          const otSockAddr *aPeer,
                                          void             *aContext)
    {
        return MapEnum(static_cast<ServerTracker *>(aContext)->OnAccept(AsCoreType(aServer), AsCoreType(aConn),
                                                                        AsCoreType(aPeer)));
    }

    TcpAcceptAction OnAccept(TcpServer &aServer, TcpConnection &aConn, const Ip6::SockAddr &aPeer)
    {
        ConnTracker *tracker = mNextTracker;

        mAcceptCount++;
        mLastPeer = aPeer;

        SuccessOrQuit(aConn.GetInfo(mInfoInAccept));

        if (mStopOnAccept)
        {
            mStopOnAccept = false;
            mServer       = nullptr;
            aServer.Stop();
        }

        if (mAbortOtherOnAccept != nullptr)
        {
            TcpConnection *toAbort = mAbortOtherOnAccept;

            mAbortOtherOnAccept = nullptr;
            toAbort->Abort();
        }

        if (mCloseConnOnAccept)
        {
            mCloseConnOnAccept = false;
            aConn.Close();
            return mAction;
        }

        if (mAbortConnOnAccept)
        {
            mAbortConnOnAccept = false;
            aConn.Abort();
            return mAction;
        }

        if (mAction == TcpService::kAcceptActionAccept)
        {
            if ((tracker == nullptr) && !mTrackers.empty())
            {
                tracker = mTrackers.back();
                mTrackers.pop_back();
            }

            if (tracker != nullptr)
            {
                tracker->mConn = &aConn;
                aConn.SetCallback(ConnTracker::HandleEvent, tracker);
            }

            if (mSetNoDelay)
            {
                SuccessOrQuit(aConn.SetNoDelay(true));
            }

            if (mOverrideRxWindow > 0)
            {
                SuccessOrQuit(aConn.SetRxWindowMax(mOverrideRxWindow));
            }
        }

        return mAction;
    }
};

static void TestConnectListenAcceptRefuseAndInfo(void)
{
    Core             nexus;
    Node            &server = nexus.CreateNode();
    Node            &client = nexus.CreateNode();
    Ip6::Address     serverAddr;
    Ip6::Address     clientAddr;
    ServerTracker    srvTracker;
    ConnTracker      srvConn;
    ConnTracker      cliConn;
    TcpServerConfig  srvCfg;
    TcpConnectConfig cliCfg;
    TcpServer       *serverHandle = nullptr;
    TcpServer       *dupHandle    = nullptr;
    TcpConnection   *connHandle   = nullptr;
    TcpConnInfo      info;
    uint16_t         serverInitBufs;
    uint16_t         clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestConnectListenAcceptRefuseAndInfo");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);

    serverInitBufs = GetAllocatedBufferCount(server);
    clientInitBufs = GetAllocatedBufferCount(client);

    srvCfg.Clear();
    VerifyOrQuit(server.Get<TcpService>().Listen(srvCfg, serverHandle) == kErrorInvalidArgs);
    VerifyOrQuit(serverHandle == nullptr);

    srvCfg.GetLocalAddr().SetPort(kTestPort);
    VerifyOrQuit(server.Get<TcpService>().Listen(srvCfg, serverHandle) == kErrorInvalidArgs);

    srvCfg.mAcceptCallback = ServerTracker::HandleAccept;
    srvCfg.mContext        = &srvTracker;

    SuccessOrQuit(srvCfg.GetLocalAddr().GetAddress().FromString("ff02::1"));
    VerifyOrQuit(server.Get<TcpService>().Listen(srvCfg, serverHandle) == kErrorInvalidArgs);

    srvCfg.SetNetif(Ip6::kNetifUnspecified);
    srvCfg.GetLocalAddr().SetAddress(serverAddr);
    srvCfg.mMaxRxWindow = 3000;
    srvCfg.mMaxTxQueue  = 2000;
    SuccessOrQuit(server.Get<TcpService>().Listen(srvCfg, serverHandle));
    VerifyOrQuit(serverHandle != nullptr);
    srvTracker.mServer = serverHandle;

    VerifyOrQuit(server.Get<TcpService>().Listen(srvCfg, dupHandle) == kErrorAlready);
    VerifyOrQuit(dupHandle == nullptr);
    nexus.AdvanceTime(0);
    VerifyOrQuit(server.Get<TcpService>().GetActiveServerCount() == 1);

    cliCfg.Clear();
    VerifyOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle) == kErrorInvalidArgs);

    cliCfg.GetPeerAddr().SetPort(kTestPort);
    VerifyOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle) == kErrorInvalidArgs);

    SuccessOrQuit(cliCfg.GetPeerAddr().GetAddress().FromString("ff02::1"));
    VerifyOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle) == kErrorInvalidArgs);

    cliCfg.GetPeerAddr().SetAddress(serverAddr);
    SuccessOrQuit(cliCfg.GetLocalAddr().GetAddress().FromString("ff02::1"));
    VerifyOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle) == kErrorInvalidArgs);

    {
        OwnedPtr<Message> oversized = MakeTcpMessage(client, MakePattern(120, 0x10));

        cliCfg.Clear();
        cliCfg.GetPeerAddr().SetAddress(serverAddr);
        cliCfg.GetPeerAddr().SetPort(kTestPort);
        cliCfg.mMaxTxQueue  = 64;
        cliCfg.mInitialData = oversized.Get();
        VerifyOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle) == kErrorNoBufs);
        VerifyOrQuit(connHandle == nullptr);
    }

    {
        Message::Settings badSettings(kWithLinkSecurity, Message::kPriorityNormal);

        badSettings.mPriority = 99;
        cliCfg.Clear();
        cliCfg.GetPeerAddr().SetAddress(serverAddr);
        cliCfg.GetPeerAddr().SetPort(kTestPort);
        cliCfg.mMessageSettings = &badSettings;
        VerifyOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle) == kErrorInvalidArgs);
    }

    cliConn.Reset();
    cliCfg.Clear();
    cliCfg.GetPeerAddr().SetAddress(serverAddr);
    cliCfg.GetPeerAddr().SetPort(kAltPort);
    cliCfg.mCallback = ConnTracker::HandleEvent;
    cliCfg.mContext  = &cliConn;
    SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
    VerifyOrQuit(connHandle->GetMessageSettings().IsLinkSecurityEnabled());
    VerifyOrQuit(connHandle->GetMessageSettings().GetPriority() == Message::kPriorityNormal);
    cliConn.mConn = connHandle;
    nexus.AdvanceTime(10);
    VerifyOrQuit(cliConn.mConnectedCount == 0);
    VerifyOrQuit(cliConn.mDisconnectedCount == 1);
    VerifyOrQuit(cliConn.mLastReason == TcpService::kDisconnectReasonRefused);
    VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);

    for (TcpAcceptAction rejectAction : {TcpService::kAcceptActionRefuse, TcpService::kAcceptActionDefer})
    {
        cliConn.Reset();
        srvTracker.mAction      = rejectAction;
        srvTracker.mAcceptCount = 0;

        cliCfg.GetPeerAddr().SetPort(kTestPort);
        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        nexus.AdvanceTime(10);
        VerifyOrQuit(srvTracker.mAcceptCount == 1);
        VerifyOrQuit(cliConn.mConnectedCount == 0);
        VerifyOrQuit(cliConn.mDisconnectedCount == 1);
        VerifyOrQuit(cliConn.mLastReason == TcpService::kDisconnectReasonRefused);
        VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == 0);
        VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
    }

    // Explicit `mMessageSettings` overrides the default secure/normal settings.
    {
        Message::Settings customSettings(kNoLinkSecurity, Message::kPriorityHigh);

        cliConn.Reset();
        srvConn.Reset();
        srvTracker.mAction           = TcpService::kAcceptActionAccept;
        srvTracker.mNextTracker      = &srvConn;
        srvTracker.mSetNoDelay       = true;
        srvTracker.mOverrideRxWindow = 4096;

        cliCfg.Clear();
        cliCfg.GetLocalAddr().SetAddress(clientAddr);
        cliCfg.GetLocalAddr().SetPort(54321);
        cliCfg.GetPeerAddr().SetAddress(serverAddr);
        cliCfg.GetPeerAddr().SetPort(kTestPort);
        cliCfg.mCallback        = ConnTracker::HandleEvent;
        cliCfg.mContext         = &cliConn;
        cliCfg.mMaxRxWindow     = 1500;
        cliCfg.mMaxTxQueue      = 1800;
        cliCfg.mMessageSettings = &customSettings;
        cliCfg.mNoDelay         = true;
        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        cliConn.mConn = connHandle;

        // Mutating caller's local `customSettings` after `Connect()` must not affect the connection.
        customSettings = Message::Settings(kWithLinkSecurity, Message::kPriorityLow);
        VerifyOrQuit(!connHandle->GetMessageSettings().IsLinkSecurityEnabled());
        VerifyOrQuit(connHandle->GetMessageSettings().GetPriority() == Message::kPriorityHigh);
    }

    nexus.AdvanceTime(10);

    VerifyOrQuit(cliConn.mConnectedCount == 1);
    VerifyOrQuit(srvConn.mConnectedCount == 1);
    VerifyOrQuit(srvTracker.mInfoInAccept.GetDisconnectReason() == TcpService::kDisconnectReasonNone);
    VerifyOrQuit(srvTracker.mInfoInAccept.GetPeerAddr().GetPort() == 54321);
    VerifyOrQuit(srvTracker.mInfoInAccept.GetPeerAddr().GetAddress() == clientAddr);
    VerifyOrQuit(srvTracker.mInfoInAccept.GetLocalAddr().GetPort() == kTestPort);
    VerifyOrQuit(srvTracker.mInfoInAccept.mRxWindowBytes == 3000);
    VerifyOrQuit(srvTracker.mInfoInAccept.mTxFreeBytes == 2000);

    SuccessOrQuit(srvConn.mConn->GetInfo(info));
    VerifyOrQuit(info.mRxWindowBytes == 4096);
    VerifyOrQuit(info.mTxFreeBytes == 2000);

    SuccessOrQuit(cliConn.mConn->GetInfo(info));
    VerifyOrQuit(info.GetLocalAddr().GetPort() == 54321);
    VerifyOrQuit(info.GetPeerAddr().GetPort() == kTestPort);
    VerifyOrQuit(info.GetDisconnectReason() == TcpService::kDisconnectReasonNone);
    VerifyOrQuit(info.mRxWindowBytes == 1500);
    VerifyOrQuit(info.mTxFreeBytes == 1800);

    SuccessOrQuit(cliConn.mConn->SetNoDelay(false));
    SuccessOrQuit(cliConn.mConn->SetKeepAlive(true, 30000, 5000, 3));
    SuccessOrQuit(cliConn.mConn->SetKeepAlive(false, 0, 0, 0));
    VerifyOrQuit(cliConn.mConn->SetKeepAlive(true, 0, 5000, 3) == kErrorInvalidArgs);
    VerifyOrQuit(cliConn.mConn->SetKeepAlive(true, 30000, 0, 3) == kErrorInvalidArgs);
    VerifyOrQuit(cliConn.mConn->SetKeepAlive(true, 30000, 5000, 0) == kErrorInvalidArgs);
    VerifyOrQuit(cliConn.mConn->SetRxWindowMax(0) == kErrorInvalidArgs);
    SuccessOrQuit(cliConn.mConn->SetRxWindowMax(2048));
    SuccessOrQuit(cliConn.mConn->GetInfo(info));
    VerifyOrQuit(info.mRxWindowBytes == 2048);

    cliConn.mDetachedByTest = true;
    cliConn.mConn->Close();
    serverHandle->Stop();
    nexus.AdvanceTime(10);

    VerifyOrQuit(cliConn.mCallbacksAfterDetach == 0);
    VerifyOrQuit(srvConn.mDisconnectedCount == 1);
    VerifyOrQuit(srvConn.mLastReason == TcpService::kDisconnectReasonClosed);
    VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(server.Get<TcpService>().GetActiveServerCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(server) == serverInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(client) == clientInitBufs);
}

static void TestMessageAndByteStreamApis(void)
{
    Core                 nexus;
    Node                &server = nexus.CreateNode();
    Node                &client = nexus.CreateNode();
    Ip6::Address         serverAddr;
    Ip6::Address         clientAddr;
    ServerTracker        srvTracker;
    ConnTracker          srvConn;
    ConnTracker          cliConn;
    TcpServerConfig      srvCfg;
    TcpConnectConfig     cliCfg;
    TcpServer           *serverHandle = nullptr;
    TcpConnection       *connHandle   = nullptr;
    const Message       *rxMsg        = nullptr;
    TcpConnInfo          info;
    std::vector<uint8_t> msgPayload1 = MakePattern(900, 0x21);
    std::vector<uint8_t> msgPayload2 = MakePattern(700, 0x42);
    std::vector<uint8_t> bytePayload = MakePattern(1100, 0x84);
    std::vector<uint8_t> expectedAtServer;
    uint16_t             written = 0;
    uint16_t             serverInitBufs;
    uint16_t             clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestMessageAndByteStreamApis");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);

    serverInitBufs = GetAllocatedBufferCount(server);
    clientInitBufs = GetAllocatedBufferCount(client);

    srvCfg.Clear();
    srvCfg.GetLocalAddr().SetAddress(serverAddr);
    srvCfg.GetLocalAddr().SetPort(kTestPort);
    srvCfg.mAcceptCallback  = ServerTracker::HandleAccept;
    srvCfg.mContext         = &srvTracker;
    srvCfg.mMaxRxWindow     = 3000;
    srvTracker.mNextTracker = &srvConn;
    SuccessOrQuit(server.Get<TcpService>().Listen(srvCfg, serverHandle));

    cliCfg.Clear();
    cliCfg.GetPeerAddr().SetAddress(serverAddr);
    cliCfg.GetPeerAddr().SetPort(kTestPort);
    cliCfg.mCallback = ConnTracker::HandleEvent;
    cliCfg.mContext  = &cliConn;
    SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
    cliConn.mConn = connHandle;
    VerifyOrQuit(connHandle->GetMessageSettings().IsLinkSecurityEnabled());
    VerifyOrQuit(connHandle->GetMessageSettings().GetPriority() == Message::kPriorityNormal);
    nexus.AdvanceTime(10);

    VerifyOrQuit(cliConn.mConnectedCount == 1);
    VerifyOrQuit(srvConn.mConnectedCount == 1);

    srvConn.mKeepRx = true;
    SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, nullptr, 0));
    SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, msgPayload1));
    SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, msgPayload2));

    cliConn.mUseByteRead   = true;
    cliConn.mReadChunkSize = 113;
    SuccessOrQuit(srvConn.mConn->Send(nullptr, 0, 0, &written));
    VerifyOrQuit(written == 0);
    VerifyOrQuit(srvConn.mConn->Send(nullptr, 10, 0, &written) == kErrorInvalidArgs);
    SuccessOrQuit(srvConn.mConn->Send(bytePayload.data(), static_cast<uint16_t>(bytePayload.size()), 0, &written));
    VerifyOrQuit(written == bytePayload.size());

    nexus.AdvanceTime(20);

    expectedAtServer.insert(expectedAtServer.end(), msgPayload1.begin(), msgPayload1.end());
    expectedAtServer.insert(expectedAtServer.end(), msgPayload2.begin(), msgPayload2.end());

    SuccessOrQuit(srvConn.mConn->GetInfo(info));
    VerifyOrQuit(info.mRxQueuedBytes == expectedAtServer.size());
    VerifyOrQuit(info.mRxWindowBytes == 3000 - expectedAtServer.size());

    rxMsg = srvConn.mConn->GetRxMessage();
    VerifyOrQuit(rxMsg != nullptr);
    VerifyOrQuit(rxMsg->GetLength() == expectedAtServer.size());

    VerifyOrQuit(srvConn.mConn->ConsumeRx(static_cast<uint16_t>(expectedAtServer.size() + 1)) == kErrorInvalidArgs);
    SuccessOrQuit(srvConn.mConn->ConsumeRx(0));

    {
        std::vector<uint8_t> firstPart(500);
        std::vector<uint8_t> secondPart(expectedAtServer.size() - 500);

        VerifyOrQuit(rxMsg->ReadBytes(/* aOffset */ 0, firstPart.data(), 500) == 500);
        SuccessOrQuit(srvConn.mConn->ConsumeRx(500));

        rxMsg = srvConn.mConn->GetRxMessage();
        VerifyOrQuit(rxMsg != nullptr);
        VerifyOrQuit(rxMsg->GetLength() == secondPart.size());
        VerifyOrQuit(rxMsg->ReadBytes(/* aOffset */ 0, secondPart.data(), static_cast<uint16_t>(secondPart.size())) ==
                     secondPart.size());
        SuccessOrQuit(srvConn.mConn->ConsumeRx(static_cast<uint16_t>(secondPart.size())));

        VerifyOrQuit(srvConn.mConn->GetRxMessage() == nullptr);
        SuccessOrQuit(srvConn.mConn->GetInfo(info));
        VerifyOrQuit(info.mRxQueuedBytes == 0);
        VerifyOrQuit(info.mRxWindowBytes == 3000);

        firstPart.insert(firstPart.end(), secondPart.begin(), secondPart.end());
        VerifyOrQuit(firstPart == expectedAtServer);
    }

    VerifyOrQuit(cliConn.mReceivedData == bytePayload);

    SuccessOrQuit(cliConn.mConn->ShutdownSend());
    VerifyOrQuit(cliConn.mConn->ShutdownSend() == kErrorInvalidState);

    {
        OwnedPtr<Message> rejectedMsg = MakeTcpMessage(client, MakePattern(32, 0xaa));

        VerifyOrQuit(cliConn.mConn->SendMessage(*rejectedMsg, 0) == kErrorInvalidState);
    }

    VerifyOrQuit(cliConn.mConn->Send(bytePayload.data(), 10, 0, &written) == kErrorInvalidState);
    VerifyOrQuit(written == 0);

    nexus.AdvanceTime(10);
    VerifyOrQuit(cliConn.mDisconnectedCount == 1);
    VerifyOrQuit(cliConn.mLastReason == TcpService::kDisconnectReasonClosed);
    VerifyOrQuit(srvConn.mDisconnectedCount == 1);
    VerifyOrQuit(srvConn.mLastReason == TcpService::kDisconnectReasonClosed);

    serverHandle->Stop();
    nexus.AdvanceTime(0);

    VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(server) == serverInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(client) == clientInitBufs);
}

static void TestInitialDataBackpressureAndSendMore(void)
{
    static constexpr uint32_t kSmallTxCap = 200;

    Core                 nexus;
    Node                &server = nexus.CreateNode();
    Node                &client = nexus.CreateNode();
    Ip6::Address         serverAddr;
    Ip6::Address         clientAddr;
    ServerTracker        srvTracker;
    ConnTracker          srvConn;
    ConnTracker          cliConn;
    TcpServerConfig      srvCfg;
    TcpConnectConfig     cliCfg;
    TcpServer           *serverHandle = nullptr;
    TcpConnection       *connHandle   = nullptr;
    TcpConnInfo          info;
    std::vector<uint8_t> initPayload   = MakePattern(96, 0x11);
    std::vector<uint8_t> followPayload = MakePattern(64, 0x22);
    uint16_t             serverInitBufs;
    uint16_t             clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestInitialDataBackpressureAndSendMore");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);

    serverInitBufs = GetAllocatedBufferCount(server);
    clientInitBufs = GetAllocatedBufferCount(client);

    // 1. `mInitialData` freed automatically when connection is refused.
    {
        OwnedPtr<Message> initMsg = MakeTcpMessage(client, initPayload);

        cliConn.Reset();
        cliCfg.Clear();
        cliCfg.GetPeerAddr().SetAddress(serverAddr);
        cliCfg.GetPeerAddr().SetPort(kAltPort);
        cliCfg.mCallback    = ConnTracker::HandleEvent;
        cliCfg.mContext     = &cliConn;
        cliCfg.mInitialData = initMsg.Get();
        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        IgnoreReturnValue(initMsg.Release());
        nexus.AdvanceTime(10);
        VerifyOrQuit(cliConn.mDisconnectedCount == 1);
        VerifyOrQuit(cliConn.mLastReason == TcpService::kDisconnectReasonRefused);
        VerifyOrQuit(GetAllocatedBufferCount(client) == clientInitBufs);
    }

    // 2. `mInitialData` sent in strict FIFO order ahead of data sent inside `kEventConnected`.
    srvCfg.Clear();
    srvCfg.GetLocalAddr().SetAddress(serverAddr);
    srvCfg.GetLocalAddr().SetPort(kTestPort);
    srvCfg.mAcceptCallback  = ServerTracker::HandleAccept;
    srvCfg.mContext         = &srvTracker;
    srvTracker.mNextTracker = &srvConn;
    SuccessOrQuit(server.Get<TcpService>().Listen(srvCfg, serverHandle));

    cliConn.Reset();
    srvConn.Reset();
    cliConn.mNode            = &client;
    cliConn.mAction          = ConnTracker::kActionSendMsgOnConnected;
    cliConn.mSendOnConnected = followPayload;

    {
        OwnedPtr<Message> initMsg = MakeTcpMessage(client, initPayload);

        cliCfg.Clear();
        cliCfg.GetPeerAddr().SetAddress(serverAddr);
        cliCfg.GetPeerAddr().SetPort(kTestPort);
        cliCfg.mCallback    = ConnTracker::HandleEvent;
        cliCfg.mContext     = &cliConn;
        cliCfg.mMaxTxQueue  = kSmallTxCap;
        cliCfg.mInitialData = initMsg.Get();

        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        IgnoreReturnValue(initMsg.Release());
        cliConn.mConn = connHandle;
    }

    SuccessOrQuit(cliConn.mConn->GetInfo(info));
    VerifyOrQuit(info.mTxQueuedBytes == initPayload.size());
    VerifyOrQuit(info.mTxFreeBytes == kSmallTxCap - initPayload.size());

    nexus.AdvanceTime(20);

    {
        std::vector<uint8_t> expected = initPayload;

        expected.insert(expected.end(), followPayload.begin(), followPayload.end());
        VerifyOrQuit(cliConn.mConnectedCount == 1);
        VerifyOrQuit(srvConn.mConnectedCount == 1);
        VerifyOrQuit(srvConn.mReceivedData == expected);
    }

    // 3. `mMaxTxQueue` backpressure, partial byte Send, ownership preservation on NO_BUFS, and SEND_READY.
    srvConn.mReceivedData.clear();
    cliConn.mSendReadyCount = 0;

    client.mTcp.SetMaxTxBufferSize(64);
    server.mTcp.SetRxPaused(true);

    {
        std::vector<uint8_t> chunk1  = MakePattern(150, 0x31);
        std::vector<uint8_t> chunk2  = MakePattern(100, 0x32);
        std::vector<uint8_t> chunk3  = MakePattern(100, 0x33);
        OwnedPtr<Message>    msg2    = MakeTcpMessage(client, chunk2);
        uint16_t             written = 0;
        std::vector<uint8_t> expected;

        VerifyOrQuit(cliConn.mConn->SendMessage(*msg2, 1u << 5) == kErrorInvalidArgs);

        SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, chunk1));

        VerifyOrQuit(cliConn.mConn->SendMessage(*msg2, 0) == kErrorNoBufs);

        SuccessOrQuit(cliConn.mConn->Send(chunk3.data(), static_cast<uint16_t>(chunk3.size()), 0, &written));
        VerifyOrQuit(written == 50);

        SuccessOrQuit(cliConn.mConn->GetInfo(info));
        VerifyOrQuit(info.mTxQueuedBytes == kSmallTxCap);
        VerifyOrQuit(info.mTxFreeBytes == 0);

        VerifyOrQuit(cliConn.mConn->Send(chunk3.data() + 50, 50, 0, &written) == kErrorNoBufs);
        VerifyOrQuit(written == 0);

        nexus.AdvanceTime(10);
        VerifyOrQuit(cliConn.mSendReadyCount == 0);

        server.mTcp.SetRxPaused(false);
        nexus.AdvanceTime(20);

        VerifyOrQuit(cliConn.mSendReadyCount >= 1);
        SuccessOrQuit(cliConn.mConn->GetInfo(info));
        VerifyOrQuit(info.mTxQueuedBytes == 0);
        VerifyOrQuit(info.mTxFreeBytes == kSmallTxCap);

        SendOwnedMessage(*cliConn.mConn, msg2.PassOwnership());
        SuccessOrQuit(cliConn.mConn->Send(chunk3.data() + 50, 50, 0, &written));
        VerifyOrQuit(written == 50);
        nexus.AdvanceTime(20);

        expected.insert(expected.end(), chunk1.begin(), chunk1.end());
        expected.insert(expected.end(), chunk3.begin(), chunk3.begin() + 50);
        expected.insert(expected.end(), chunk2.begin(), chunk2.end());
        expected.insert(expected.end(), chunk3.begin() + 50, chunk3.end());
        VerifyOrQuit(srvConn.mReceivedData == expected);
    }

    // 4. `kSendMore` coalescing + deferred flush safety when no follow-up send arrives.
    client.mTcp.SetMaxTxBufferSize(0);
    srvConn.mReceivedData.clear();

    {
        std::vector<uint8_t> partA = MakePattern(30, 0x51);
        std::vector<uint8_t> partB = MakePattern(40, 0x52);
        std::vector<uint8_t> partC = MakePattern(50, 0x53);
        std::vector<uint8_t> partD = MakePattern(25, 0x54);
        std::vector<uint8_t> expected;

        SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, partA), TcpService::kSendMore);
        SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, partB), TcpService::kSendMore);

        SuccessOrQuit(cliConn.mConn->GetInfo(info));
        VerifyOrQuit(info.mTxQueuedBytes == partA.size() + partB.size());

        SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, partC));
        nexus.AdvanceTime(10);

        // Standalone `kSendMore` with no subsequent call must still flush via deferred tasklet.
        SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, partD), TcpService::kSendMore);
        nexus.AdvanceTime(10);

        // Corked `kSendMore` auto-flushes when a subsequent `SendMessage()` hits `kErrorNoBufs`.
        {
            std::vector<uint8_t> partE       = MakePattern(120, 0x55);
            OwnedPtr<Message>    oversizedTx = MakeTcpMessage(client, MakePattern(120, 0x56));

            SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, partE), TcpService::kSendMore);
            VerifyOrQuit(cliConn.mConn->SendMessage(*oversizedTx, 0) == kErrorNoBufs);
            nexus.AdvanceTime(10);

            expected.insert(expected.end(), partA.begin(), partA.end());
            expected.insert(expected.end(), partB.begin(), partB.end());
            expected.insert(expected.end(), partC.begin(), partC.end());
            expected.insert(expected.end(), partD.begin(), partD.end());
            expected.insert(expected.end(), partE.begin(), partE.end());
            VerifyOrQuit(srvConn.mReceivedData == expected);
        }
    }

    // 5. Zero-length `mInitialData` is freed cleanly on success, and `kNetifBackbone` connects cleanly.
    {
        ServerTracker     bbSrvTracker;
        ConnTracker       bbSrvConn;
        ConnTracker       bbCliConn;
        TcpServerConfig   bbSrvCfg;
        TcpConnectConfig  bbCliCfg;
        TcpServer        *bbServerHandle = nullptr;
        TcpConnection    *bbConnHandle   = nullptr;
        OwnedPtr<Message> emptyInit      = MakeTcpMessage(client, nullptr, 0);

        server.Get<BorderRouter::InfraIf>().Init(/* aInfraIfIndex */ 1, /* aInfraIfIsRunning */ true);
        client.Get<BorderRouter::InfraIf>().Init(/* aInfraIfIndex */ 1, /* aInfraIfIsRunning */ true);

        bbSrvCfg.Clear();
        bbSrvCfg.GetLocalAddr().SetAddress(serverAddr);
        bbSrvCfg.GetLocalAddr().SetPort(kAltPort);
        bbSrvCfg.SetNetif(Ip6::kNetifBackbone);
        bbSrvCfg.mAcceptCallback  = ServerTracker::HandleAccept;
        bbSrvCfg.mContext         = &bbSrvTracker;
        bbSrvTracker.mNextTracker = &bbSrvConn;
        SuccessOrQuit(server.Get<TcpService>().Listen(bbSrvCfg, bbServerHandle));

        bbCliCfg.Clear();
        bbCliCfg.GetPeerAddr().SetAddress(serverAddr);
        bbCliCfg.GetPeerAddr().SetPort(kAltPort);
        bbCliCfg.SetNetif(Ip6::kNetifBackbone);
        bbCliCfg.mCallback    = ConnTracker::HandleEvent;
        bbCliCfg.mContext     = &bbCliConn;
        bbCliCfg.mInitialData = emptyInit.Get();
        SuccessOrQuit(client.Get<TcpService>().Connect(bbCliCfg, bbConnHandle));
        IgnoreReturnValue(emptyInit.Release());
        nexus.AdvanceTime(10);

        VerifyOrQuit(bbCliConn.mConnectedCount == 1);
        VerifyOrQuit(bbSrvConn.mConnectedCount == 1);

        bbCliConn.mDetachedByTest = true;
        bbConnHandle->Close();
        bbServerHandle->Stop();
        nexus.AdvanceTime(10);

        server.Get<BorderRouter::InfraIf>().Deinit();
        client.Get<BorderRouter::InfraIf>().Deinit();
    }

    cliConn.mDetachedByTest = true;
    cliConn.mConn->Close();
    serverHandle->Stop();
    nexus.AdvanceTime(10);

    VerifyOrQuit(cliConn.mCallbacksAfterDetach == 0);
    VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(server) == serverInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(client) == clientInitBufs);
}

static void TestFireAndForgetCloseAndAbort(void)
{
    Core             nexus;
    Node            &server = nexus.CreateNode();
    Node            &client = nexus.CreateNode();
    Ip6::Address     serverAddr;
    Ip6::Address     clientAddr;
    ServerTracker    srvTracker;
    ConnTracker      srvConn;
    ConnTracker      cliConn;
    TcpServerConfig  srvCfg;
    TcpConnectConfig cliCfg;
    TcpServer       *serverHandle = nullptr;
    TcpConnection   *connHandle   = nullptr;
    uint16_t         serverInitBufs;
    uint16_t         clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestFireAndForgetCloseAndAbort");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);

    serverInitBufs = GetAllocatedBufferCount(server);
    clientInitBufs = GetAllocatedBufferCount(client);

    srvCfg.Clear();
    srvCfg.GetLocalAddr().SetAddress(serverAddr);
    srvCfg.GetLocalAddr().SetPort(kTestPort);
    srvCfg.mAcceptCallback  = ServerTracker::HandleAccept;
    srvCfg.mContext         = &srvTracker;
    srvTracker.mNextTracker = &srvConn;
    SuccessOrQuit(server.Get<TcpService>().Listen(srvCfg, serverHandle));

    cliCfg.Clear();
    cliCfg.GetPeerAddr().SetAddress(serverAddr);
    cliCfg.GetPeerAddr().SetPort(kTestPort);
    cliCfg.mCallback = ConnTracker::HandleEvent;
    cliCfg.mContext  = &cliConn;

    // 1. Fire-and-forget Close drains normal + corked TX, discards peer RX without pinning buffers, and fires 0 cbs.
    {
        std::vector<uint8_t> part1    = MakePattern(120, 0x61);
        std::vector<uint8_t> part2    = MakePattern(80, 0x62);
        std::vector<uint8_t> peerSpam = MakePattern(1500, 0x65);
        std::vector<uint8_t> expected = part1;
        uint16_t             clientBufsDuringDrain;

        expected.insert(expected.end(), part2.begin(), part2.end());

        cliConn.Reset();
        srvConn.Reset();
        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        cliConn.mConn = connHandle;
        nexus.AdvanceTime(10);

        cliConn.mKeepRx = true;
        SendOwnedMessage(*srvConn.mConn, MakeTcpMessage(server, MakePattern(400, 0x64)));
        nexus.AdvanceTime(10);
        VerifyOrQuit(cliConn.mConn->GetRxMessage() != nullptr);

        client.mTcp.SetMaxTxBufferSize(64);
        server.mTcp.SetRxPaused(true);
        SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, part1));
        SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, part2), TcpService::kSendMore);

        cliConn.mDetachedByTest = true;
        cliConn.mConn->Close();

        clientBufsDuringDrain = GetAllocatedBufferCount(client);
        SendOwnedMessage(*srvConn.mConn, MakeTcpMessage(server, peerSpam));
        nexus.AdvanceTime(10);
        VerifyOrQuit(GetAllocatedBufferCount(client) <= clientBufsDuringDrain);

        server.mTcp.SetRxPaused(false);
        nexus.AdvanceTime(20);

        VerifyOrQuit(cliConn.mCallbacksAfterDetach == 0);
        VerifyOrQuit(srvConn.mReceivedData == expected);
        VerifyOrQuit(srvConn.mDisconnectedCount == 1);
        VerifyOrQuit(srvConn.mLastReason == TcpService::kDisconnectReasonClosed);
        VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
        VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == 0);
    }

    // 2. Fire-and-forget Close while connecting frees `mInitialData` and suppresses all callbacks.
    {
        TcpConnectConfig  initCfg = cliCfg;
        OwnedPtr<Message> initMsg = MakeTcpMessage(client, MakePattern(64, 0x63));

        cliConn.Reset();
        srvConn.Reset();
        initCfg.mInitialData = initMsg.Get();
        SuccessOrQuit(client.Get<TcpService>().Connect(initCfg, connHandle));
        IgnoreReturnValue(initMsg.Release());
        cliConn.mDetachedByTest = true;
        connHandle->Close();
        nexus.AdvanceTime(10);

        VerifyOrQuit(cliConn.mCallbacksAfterDetach == 0);
        VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
        VerifyOrQuit(GetAllocatedBufferCount(client) == clientInitBufs);
    }

    // 3. Fire-and-forget Abort discards TX/RX, emits zero callbacks to aborter, and delivers RESET to peer.
    {
        cliConn.Reset();
        srvConn.Reset();
        client.mTcp.SetMaxTxBufferSize(0);
        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        cliConn.mConn = connHandle;
        nexus.AdvanceTime(10);

        cliConn.mKeepRx = true;
        SendOwnedMessage(*srvConn.mConn, MakeTcpMessage(server, MakePattern(100, 0x71)));
        nexus.AdvanceTime(10);
        VerifyOrQuit(cliConn.mConn->GetRxMessage() != nullptr);

        client.mTcp.SetMaxTxBufferSize(64);
        server.mTcp.SetRxPaused(true);
        SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, MakePattern(200, 0x72)));

        cliConn.mDetachedByTest = true;
        cliConn.mConn->Abort();

        server.mTcp.SetRxPaused(false);
        nexus.AdvanceTime(10);

        VerifyOrQuit(cliConn.mCallbacksAfterDetach == 0);
        VerifyOrQuit(srvConn.mReceivedData.empty());
        VerifyOrQuit(srvConn.mDisconnectedCount == 1);
        VerifyOrQuit(srvConn.mLastReason == TcpService::kDisconnectReasonReset);
        VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
        VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == 0);
    }

    // 4. Unread RX data remains readable inside `kEventDisconnected`.
    {
        std::vector<uint8_t> tailData = MakePattern(90, 0x79);

        cliConn.Reset();
        srvConn.Reset();
        client.mTcp.SetMaxTxBufferSize(0);
        cliConn.mKeepRx           = true;
        cliConn.mUseByteRead      = true;
        cliConn.mReadOnDisconnect = true;

        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        cliConn.mConn = connHandle;
        nexus.AdvanceTime(10);

        SendOwnedMessage(*srvConn.mConn, MakeTcpMessage(server, tailData));
        srvConn.mDetachedByTest = true;
        srvConn.mConn->Close();
        nexus.AdvanceTime(20);

        VerifyOrQuit(cliConn.mDisconnectedCount == 1);
        VerifyOrQuit(cliConn.mLastReason == TcpService::kDisconnectReasonClosed);
        VerifyOrQuit(cliConn.mReceivedData == tailData);
    }

    serverHandle->Stop();
    nexus.AdvanceTime(0);

    VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(server) == serverInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(client) == clientInitBufs);
}

static void TestReentrantCallbacks(void)
{
    Core             nexus;
    Node            &server = nexus.CreateNode();
    Node            &client = nexus.CreateNode();
    Ip6::Address     serverAddr;
    Ip6::Address     clientAddr;
    Ip6::Address     loopbackAddr;
    ServerTracker    srvTracker;
    ConnTracker      srvConn;
    ConnTracker      cliConn;
    TcpServerConfig  srvCfg;
    TcpConnectConfig cliCfg;
    TcpServer       *serverHandle = nullptr;
    TcpConnection   *connHandle   = nullptr;
    uint16_t         serverInitBufs;
    uint16_t         clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestReentrantCallbacks");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);
    SuccessOrQuit(loopbackAddr.FromString(kLoopbackAddr));

    serverInitBufs = GetAllocatedBufferCount(server);
    clientInitBufs = GetAllocatedBufferCount(client);

    srvCfg.Clear();
    srvCfg.GetLocalAddr().SetAddress(serverAddr);
    srvCfg.GetLocalAddr().SetPort(kTestPort);
    srvCfg.mAcceptCallback  = ServerTracker::HandleAccept;
    srvCfg.mContext         = &srvTracker;
    srvTracker.mNextTracker = &srvConn;
    SuccessOrQuit(server.Get<TcpService>().Listen(srvCfg, serverHandle));
    srvTracker.mServer = serverHandle;

    cliCfg.Clear();
    cliCfg.GetPeerAddr().SetAddress(serverAddr);
    cliCfg.GetPeerAddr().SetPort(kTestPort);
    cliCfg.mCallback = ConnTracker::HandleEvent;
    cliCfg.mContext  = &cliConn;

    // 1. Reentrant Close inside `kEventConnected` (with `mInitialData` draining to peer).
    {
        std::vector<uint8_t> initPayload = MakePattern(48, 0x81);
        OwnedPtr<Message>    initMsg     = MakeTcpMessage(client, initPayload);
        TcpConnectConfig     initCfg     = cliCfg;

        cliConn.Reset();
        srvConn.Reset();
        cliConn.mAction      = ConnTracker::kActionCloseOnConnected;
        initCfg.mInitialData = initMsg.Get();

        SuccessOrQuit(client.Get<TcpService>().Connect(initCfg, connHandle));
        IgnoreReturnValue(initMsg.Release());
        nexus.AdvanceTime(20);

        VerifyOrQuit(cliConn.mConnectedCount == 1);
        VerifyOrQuit(cliConn.mCallbacksAfterDetach == 0);
        VerifyOrQuit(srvConn.mReceivedData == initPayload);
        VerifyOrQuit(srvConn.mDisconnectedCount == 1);
        VerifyOrQuit(srvConn.mLastReason == TcpService::kDisconnectReasonClosed);
    }

    // 2. Reentrant Abort inside `kEventConnected`.
    {
        cliConn.Reset();
        srvConn.Reset();
        cliConn.mAction = ConnTracker::kActionAbortOnConnected;

        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        nexus.AdvanceTime(20);

        VerifyOrQuit(cliConn.mConnectedCount == 1);
        VerifyOrQuit(cliConn.mCallbacksAfterDetach == 0);
        VerifyOrQuit(srvConn.mDisconnectedCount == 1);
        VerifyOrQuit(srvConn.mLastReason == TcpService::kDisconnectReasonReset);
    }

    // 3. Reentrant Close & Abort inside `kEventReceive`.
    for (ConnTracker::ReentrantAction rxAction :
         {ConnTracker::kActionCloseOnReceive, ConnTracker::kActionAbortOnReceive})
    {
        cliConn.Reset();
        srvConn.Reset();
        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        cliConn.mConn = connHandle;
        nexus.AdvanceTime(10);

        srvConn.mAction = rxAction;
        SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, MakePattern(2000, 0x82)));
        nexus.AdvanceTime(20);

        VerifyOrQuit(srvConn.mReceiveCount == 1);
        VerifyOrQuit(srvConn.mCallbacksAfterDetach == 0);
        VerifyOrQuit(cliConn.mDisconnectedCount == 1);
        VerifyOrQuit(cliConn.mLastReason == ((rxAction == ConnTracker::kActionAbortOnReceive)
                                                 ? TcpService::kDisconnectReasonReset
                                                 : TcpService::kDisconnectReasonClosed));
    }

    // 4. Reentrant Close & Abort inside `kEventSendReady`.
    for (ConnTracker::ReentrantAction txAction :
         {ConnTracker::kActionCloseOnSendReady, ConnTracker::kActionAbortOnSendReady})
    {
        cliConn.Reset();
        srvConn.Reset();
        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        cliConn.mConn = connHandle;
        nexus.AdvanceTime(10);

        cliConn.mAction = txAction;
        SendOwnedMessage(*cliConn.mConn, MakeTcpMessage(client, MakePattern(64, 0x83)));
        nexus.AdvanceTime(20);

        VerifyOrQuit(cliConn.mSendReadyCount == 1);
        VerifyOrQuit(cliConn.mCallbacksAfterDetach == 0);
        VerifyOrQuit(srvConn.mDisconnectedCount == 1);
        VerifyOrQuit(srvConn.mLastReason == ((txAction == ConnTracker::kActionAbortOnSendReady)
                                                 ? TcpService::kDisconnectReasonReset
                                                 : TcpService::kDisconnectReasonClosed));
    }

    // 5. Reentrant Close & Abort inside `kEventDisconnected` (must be harmless no-op).
    for (ConnTracker::ReentrantAction discAction :
         {ConnTracker::kActionCloseOnDisconnected, ConnTracker::kActionAbortOnDisconnected})
    {
        cliConn.Reset();
        srvConn.Reset();
        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        cliConn.mConn = connHandle;
        nexus.AdvanceTime(10);

        cliConn.mAction         = discAction;
        srvConn.mDetachedByTest = true;
        srvConn.mConn->Close();
        nexus.AdvanceTime(20);

        VerifyOrQuit(cliConn.mDisconnectedCount == 1);
        VerifyOrQuit(cliConn.mLastReason == TcpService::kDisconnectReasonClosed);
    }

    // 6. Reentrant Close / Abort on candidate `aConn` inside `AcceptCallback`.
    for (bool doAbort : {false, true})
    {
        cliConn.Reset();
        srvConn.Reset();
        srvTracker.mAction            = TcpService::kAcceptActionAccept;
        srvTracker.mCloseConnOnAccept = !doAbort;
        srvTracker.mAbortConnOnAccept = doAbort;

        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        nexus.AdvanceTime(10);

        VerifyOrQuit(cliConn.mDisconnectedCount == 1);
        VerifyOrQuit(cliConn.mLastReason == TcpService::kDisconnectReasonRefused);
        VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == 0);
        VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
    }

    // 7. Reentrant `Server::Stop()` inside `AcceptCallback` while still accepting the connection.
    {
        cliConn.Reset();
        srvConn.Reset();
        srvTracker.mAction       = TcpService::kAcceptActionAccept;
        srvTracker.mStopOnAccept = true;

        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
        cliConn.mConn = connHandle;
        nexus.AdvanceTime(10);

        VerifyOrQuit(server.Get<TcpService>().GetActiveServerCount() == 0);
        VerifyOrQuit(cliConn.mConnectedCount == 1);
        VerifyOrQuit(srvConn.mConnectedCount == 1);

        cliConn.mDetachedByTest = true;
        cliConn.mConn->Close();
        nexus.AdvanceTime(10);
    }

    // 8. Loopback `AcceptCallback` reentrantly aborting client connection on same node.
    {
        ConnTracker      loopCli;
        ConnTracker      loopSrv;
        ServerTracker    loopSrvTracker;
        TcpServerConfig  loopSrvCfg;
        TcpConnectConfig loopCliCfg;
        TcpServer       *loopServerHandle = nullptr;
        TcpConnection   *loopClientHandle = nullptr;

        loopSrvCfg.Clear();
        loopSrvCfg.GetLocalAddr().SetAddress(loopbackAddr);
        loopSrvCfg.GetLocalAddr().SetPort(kAltPort);
        loopSrvCfg.mAcceptCallback  = ServerTracker::HandleAccept;
        loopSrvCfg.mContext         = &loopSrvTracker;
        loopSrvTracker.mNextTracker = &loopSrv;
        SuccessOrQuit(server.Get<TcpService>().Listen(loopSrvCfg, loopServerHandle));

        loopCliCfg.Clear();
        loopCliCfg.GetPeerAddr().SetAddress(loopbackAddr);
        loopCliCfg.GetPeerAddr().SetPort(kAltPort);
        loopCliCfg.mCallback = ConnTracker::HandleEvent;
        loopCliCfg.mContext  = &loopCli;
        SuccessOrQuit(server.Get<TcpService>().Connect(loopCliCfg, loopClientHandle));

        loopCli.mDetachedByTest            = true;
        loopSrvTracker.mAbortOtherOnAccept = loopClientHandle;

        nexus.AdvanceTime(10);

        VerifyOrQuit(loopCli.mCallbacksAfterDetach == 0);
        VerifyOrQuit(loopSrv.mConnectedCount == 0);
        VerifyOrQuit(loopSrv.mDisconnectedCount == 1);
        VerifyOrQuit(loopSrv.mLastReason == TcpService::kDisconnectReasonReset);

        loopServerHandle->Stop();
        nexus.AdvanceTime(0);
    }

    VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(server.Get<TcpService>().GetActiveServerCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(server) == serverInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(client) == clientInitBufs);
}

static void TestPoolExhaustionAndReservedInternalSlots(void)
{
    static constexpr uint16_t kMaxConns    = TcpService::kMaxConnections;
    static constexpr uint16_t kMaxExtConns = TcpService::kMaxExternalConnections;
    static constexpr uint16_t kReservedInt = TcpService::kReservedInternalConnections;
    static constexpr uint16_t kMaxServers  = TcpService::kMaxServers;

    Core             nexus;
    Node            &server = nexus.CreateNode();
    Node            &client = nexus.CreateNode();
    Ip6::Address     serverAddr;
    Ip6::Address     clientAddr;
    ServerTracker    srvTracker;
    ConnTracker      srvTrackers[kMaxConns];
    ConnTracker      cliTrackers[kMaxConns];
    TcpServer       *servers[kMaxServers] = {};
    TcpServer       *extraServer          = nullptr;
    TcpServer       *internalServer       = nullptr;
    TcpConnection   *extraExtConn         = nullptr;
    TcpConnection   *extraIntConn         = nullptr;
    TcpServerConfig  srvCfg;
    TcpConnectConfig cliCfg;
    uint16_t         serverInitBufs;
    uint16_t         clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestPoolExhaustionAndReservedInternalSlots");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);

    serverInitBufs = GetAllocatedBufferCount(server);
    clientInitBufs = GetAllocatedBufferCount(client);

    // 1. Server pool exhaustion and reclamation.
    srvCfg.Clear();
    srvCfg.GetLocalAddr().SetAddress(serverAddr);
    srvCfg.mAcceptCallback = ServerTracker::HandleAccept;
    srvCfg.mContext        = &srvTracker;

    for (uint16_t i = 0; i < kMaxServers; i++)
    {
        srvCfg.GetLocalAddr().SetPort(static_cast<uint16_t>(kTestPort + i));
        SuccessOrQuit(server.Get<TcpService>().Listen(srvCfg, servers[i]));
        VerifyOrQuit(servers[i] != nullptr);
    }

    VerifyOrQuit(server.Get<TcpService>().GetActiveServerCount() == kMaxServers);
    srvCfg.GetLocalAddr().SetPort(static_cast<uint16_t>(kTestPort + kMaxServers));
    VerifyOrQuit(server.Get<TcpService>().Listen(srvCfg, extraServer) == kErrorNoBufs);
    VerifyOrQuit(extraServer == nullptr);

    for (uint16_t i = 0; i < kMaxServers; i++)
    {
        servers[i]->Stop();
    }

    nexus.AdvanceTime(0);
    VerifyOrQuit(server.Get<TcpService>().GetActiveServerCount() == 0);

    // 2. Start an internal server so it can accept all `kMaxConns` connections without hitting external cap.
    for (uint16_t i = 0; i < kMaxConns; i++)
    {
        srvTracker.mTrackers.push_back(&srvTrackers[kMaxConns - 1 - i]);
    }

    srvCfg.Clear();
    srvCfg.GetLocalAddr().SetAddress(serverAddr);
    srvCfg.GetLocalAddr().SetPort(kTestPort);
    srvCfg.mAcceptCallback = ServerTracker::HandleAccept;
    srvCfg.mContext        = &srvTracker;
    SuccessOrQuit(server.Get<TcpService>().ListenInternal(srvCfg, internalServer));
    VerifyOrQuit(internalServer != nullptr);

    // 3. Exhaust external connection slots on client via `Connect()`.
    cliCfg.Clear();
    cliCfg.GetPeerAddr().SetAddress(serverAddr);
    cliCfg.GetPeerAddr().SetPort(kTestPort);
    cliCfg.mCallback = ConnTracker::HandleEvent;

    for (uint16_t i = 0; i < kMaxExtConns; i++)
    {
        TcpConnection *conn = nullptr;

        cliCfg.mContext = &cliTrackers[i];
        SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, conn));
        cliTrackers[i].mConn = conn;
    }

    VerifyOrQuit(client.Get<TcpService>().Connect(cliCfg, extraExtConn) == kErrorNoBufs);
    VerifyOrQuit(extraExtConn == nullptr);

    for (uint16_t i = 0; i < kReservedInt; i++)
    {
        TcpConnection *conn = nullptr;

        cliCfg.mContext = &cliTrackers[kMaxExtConns + i];
        SuccessOrQuit(client.Get<TcpService>().ConnectInternal(cliCfg, conn));
        cliTrackers[kMaxExtConns + i].mConn = conn;
    }

    VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == kMaxConns);

    VerifyOrQuit(client.Get<TcpService>().ConnectInternal(cliCfg, extraIntConn) == kErrorNoBufs);
    VerifyOrQuit(extraIntConn == nullptr);

    nexus.AdvanceTime(20);

    for (uint16_t i = 0; i < kMaxConns; i++)
    {
        std::vector<uint8_t> payload = MakePattern(32, static_cast<uint8_t>(i + 1));

        VerifyOrQuit(cliTrackers[i].mConnectedCount == 1);
        VerifyOrQuit(srvTrackers[i].mConnectedCount == 1);
        SendOwnedMessage(*cliTrackers[i].mConn, MakeTcpMessage(client, payload));
    }

    nexus.AdvanceTime(20);

    for (uint16_t i = 0; i < kMaxConns; i++)
    {
        VerifyOrQuit(srvTrackers[i].mReceivedData == MakePattern(32, static_cast<uint8_t>(i + 1)));
        cliTrackers[i].mDetachedByTest = true;
        cliTrackers[i].mConn->Close();
    }

    internalServer->Stop();
    nexus.AdvanceTime(20);

    // 4. External server enforces `kMaxExternalConnections` on accepts while reserving `kReservedInternalConnections`.
    {
        ServerTracker  extSrvTracker;
        ConnTracker    extSrvConns[kMaxExtConns];
        ConnTracker    intClientConns[kMaxExtConns + 1];
        ConnTracker    srvIntOutConn;
        TcpServer     *extServer    = nullptr;
        TcpServer     *clientIntSrv = nullptr;
        ServerTracker  cliIntSrvTracker;
        ConnTracker    cliIntAcceptedConn;
        TcpConnection *srvIntHandle = nullptr;

        for (uint16_t i = 0; i < kMaxExtConns; i++)
        {
            extSrvTracker.mTrackers.push_back(&extSrvConns[kMaxExtConns - 1 - i]);
        }

        srvCfg.Clear();
        srvCfg.GetLocalAddr().SetAddress(serverAddr);
        srvCfg.GetLocalAddr().SetPort(kTestPort);
        srvCfg.mAcceptCallback = ServerTracker::HandleAccept;
        srvCfg.mContext        = &extSrvTracker;
        SuccessOrQuit(server.Get<TcpService>().Listen(srvCfg, extServer));

        srvCfg.Clear();
        srvCfg.GetLocalAddr().SetAddress(clientAddr);
        srvCfg.GetLocalAddr().SetPort(kAltPort);
        srvCfg.mAcceptCallback        = ServerTracker::HandleAccept;
        srvCfg.mContext               = &cliIntSrvTracker;
        cliIntSrvTracker.mNextTracker = &cliIntAcceptedConn;
        SuccessOrQuit(client.Get<TcpService>().ListenInternal(srvCfg, clientIntSrv));

        cliCfg.Clear();
        cliCfg.GetPeerAddr().SetAddress(serverAddr);
        cliCfg.GetPeerAddr().SetPort(kTestPort);
        cliCfg.mCallback = ConnTracker::HandleEvent;

        for (uint16_t i = 0; i < kMaxExtConns; i++)
        {
            TcpConnection *conn = nullptr;

            cliCfg.mContext = &intClientConns[i];
            SuccessOrQuit(client.Get<TcpService>().ConnectInternal(cliCfg, conn));
            intClientConns[i].mConn = conn;
        }

        nexus.AdvanceTime(20);
        VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == kMaxExtConns);

        // Next incoming connection to external server MUST be refused because external cap on server is full.
        {
            TcpConnection *extraConn = nullptr;

            cliCfg.mContext = &intClientConns[kMaxExtConns];
            SuccessOrQuit(client.Get<TcpService>().ConnectInternal(cliCfg, extraConn));
            nexus.AdvanceTime(20);
            VerifyOrQuit(intClientConns[kMaxExtConns].mConnectedCount == 0);
            VerifyOrQuit(intClientConns[kMaxExtConns].mDisconnectedCount == 1);
            VerifyOrQuit(intClientConns[kMaxExtConns].mLastReason == TcpService::kDisconnectReasonRefused);
        }

        // Server's own reserved internal slots MUST still succeed for `ConnectInternal()`.
        if (kReservedInt > 0)
        {
            cliCfg.Clear();
            cliCfg.GetPeerAddr().SetAddress(clientAddr);
            cliCfg.GetPeerAddr().SetPort(kAltPort);
            cliCfg.mCallback = ConnTracker::HandleEvent;
            cliCfg.mContext  = &srvIntOutConn;
            SuccessOrQuit(server.Get<TcpService>().ConnectInternal(cliCfg, srvIntHandle));
            nexus.AdvanceTime(20);
            VerifyOrQuit(srvIntOutConn.mConnectedCount == 1);
            VerifyOrQuit(cliIntAcceptedConn.mConnectedCount == 1);

            srvIntOutConn.mDetachedByTest = true;
            srvIntHandle->Close();
        }

        for (uint16_t i = 0; i < kMaxExtConns; i++)
        {
            intClientConns[i].mDetachedByTest = true;
            intClientConns[i].mConn->Close();
        }

        extServer->Stop();
        clientIntSrv->Stop();
        nexus.AdvanceTime(20);
    }

    VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(server.Get<TcpService>().GetActiveServerCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(server) == serverInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(client) == clientInitBufs);
}

static void TestNodeResetAndTeardown(void)
{
    Core             nexus;
    Node            &server = nexus.CreateNode();
    Node            &client = nexus.CreateNode();
    Ip6::Address     serverAddr;
    Ip6::Address     clientAddr;
    ServerTracker    srvTracker;
    ConnTracker      srvConn;
    ConnTracker      cliConn;
    TcpServerConfig  srvCfg;
    TcpConnectConfig cliCfg;
    TcpServer       *serverHandle = nullptr;
    TcpConnection   *connHandle   = nullptr;

    Log("---------------------------------------------------------------------------------------");
    Log("TestNodeResetAndTeardown");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);

    srvCfg.Clear();
    srvCfg.GetLocalAddr().SetAddress(serverAddr);
    srvCfg.GetLocalAddr().SetPort(kTestPort);
    srvCfg.mAcceptCallback  = ServerTracker::HandleAccept;
    srvCfg.mContext         = &srvTracker;
    srvTracker.mNextTracker = &srvConn;
    SuccessOrQuit(server.Get<TcpService>().Listen(srvCfg, serverHandle));

    cliCfg.Clear();
    cliCfg.GetPeerAddr().SetAddress(serverAddr);
    cliCfg.GetPeerAddr().SetPort(kTestPort);
    cliCfg.mCallback = ConnTracker::HandleEvent;
    cliCfg.mContext  = &cliConn;
    SuccessOrQuit(client.Get<TcpService>().Connect(cliCfg, connHandle));
    cliConn.mConn = connHandle;
    nexus.AdvanceTime(10);

    VerifyOrQuit(cliConn.mConnectedCount == 1);
    VerifyOrQuit(srvConn.mConnectedCount == 1);

    // Cork data on server before abrupt Reset to verify zero buffer leaks during `~PlatTcp()` / `~TcpService()`.
    SendOwnedMessage(*srvConn.mConn, MakeTcpMessage(server, MakePattern(100, 0x99)), TcpService::kSendMore);

    server.Reset();
    nexus.AdvanceTime(20);

    VerifyOrQuit(cliConn.mDisconnectedCount == 1);
    VerifyOrQuit(cliConn.mLastReason == TcpService::kDisconnectReasonReset);
    VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
}

struct PublicCApiConnContext
{
    otTcpConnection      *mConn              = nullptr;
    uint32_t              mConnectedCount    = 0;
    uint32_t              mReceiveCount      = 0;
    uint32_t              mSendReadyCount    = 0;
    uint32_t              mDisconnectedCount = 0;
    otTcpDisconnectReason mLastReason        = OT_TCP_DISCONNECT_REASON_NONE;
    bool                  mDetached          = false;
    uint32_t              mCallbacksAfter    = 0;
    bool                  mUseByteRead       = false;
    std::vector<uint8_t>  mReceived;

    void Reset(void)
    {
        mConn              = nullptr;
        mConnectedCount    = 0;
        mReceiveCount      = 0;
        mSendReadyCount    = 0;
        mDisconnectedCount = 0;
        mLastReason        = OT_TCP_DISCONNECT_REASON_NONE;
        mDetached          = false;
        mCallbacksAfter    = 0;
        mUseByteRead       = false;
        mReceived.clear();
    }

    static void HandleEvent(otTcpConnection *aConn, otTcpEvent aEvent, void *aContext)
    {
        PublicCApiConnContext &ctx = *static_cast<PublicCApiConnContext *>(aContext);
        otTcpConnectionInfo    info;

        if (ctx.mDetached)
        {
            ctx.mCallbacksAfter++;
            return;
        }

        SuccessOrQuit(otTcpConnectionGetInfo(aConn, &info));

        switch (aEvent)
        {
        case OT_TCP_EVENT_CONNECTED:
            ctx.mConnectedCount++;
            break;

        case OT_TCP_EVENT_RECEIVE:
            ctx.mReceiveCount++;

            if (ctx.mUseByteRead)
            {
                uint8_t  buf[64];
                uint16_t n;

                while ((n = otTcpConnectionRead(aConn, buf, sizeof(buf))) > 0)
                {
                    ctx.mReceived.insert(ctx.mReceived.end(), buf, buf + n);
                }
            }
            else
            {
                const otMessage *rxMsg = otTcpConnectionGetRxMessage(aConn);

                if (rxMsg != nullptr)
                {
                    uint16_t len = otMessageGetLength(rxMsg);

                    if (len > 0)
                    {
                        size_t oldSize = ctx.mReceived.size();

                        ctx.mReceived.resize(oldSize + len);
                        VerifyOrQuit(otMessageRead(rxMsg, 0, &ctx.mReceived[oldSize], len) == len);
                        SuccessOrQuit(otTcpConnectionConsumeRx(aConn, len));
                    }
                }
            }
            break;

        case OT_TCP_EVENT_SEND_READY:
            ctx.mSendReadyCount++;
            break;

        case OT_TCP_EVENT_DISCONNECTED:
            VerifyOrQuit(otTcpConnectionNewMessage(aConn) == nullptr);
            ctx.mDisconnectedCount++;
            ctx.mLastReason = info.mDisconnectReason;
            ctx.mConn       = nullptr;
            break;

        default:
            break;
        }
    }
};

struct PublicCApiServerContext
{
    otTcpAcceptAction      mAction       = OT_TCP_ACCEPT_ACTION_ACCEPT;
    PublicCApiConnContext *mNextConn     = nullptr;
    uint32_t               mAcceptCount  = 0;
    otTcpConnectionInfo    mInfoInAccept = {};

    static otTcpAcceptAction HandleAccept(otTcpServer      *aServer,
                                          otTcpConnection  *aConn,
                                          const otSockAddr *aPeer,
                                          void             *aContext)
    {
        OT_UNUSED_VARIABLE(aServer);

        PublicCApiServerContext &ctx = *static_cast<PublicCApiServerContext *>(aContext);

        VerifyOrQuit(aPeer != nullptr);
        ctx.mAcceptCount++;
        SuccessOrQuit(otTcpConnectionGetInfo(aConn, &ctx.mInfoInAccept));

        if ((ctx.mAction == OT_TCP_ACCEPT_ACTION_ACCEPT) && (ctx.mNextConn != nullptr))
        {
            ctx.mNextConn->mConn = aConn;
            otTcpConnectionSetCallback(aConn, PublicCApiConnContext::HandleEvent, ctx.mNextConn);
            SuccessOrQuit(otTcpConnectionSetNoDelay(aConn, true));
            SuccessOrQuit(otTcpConnectionSetKeepAlive(aConn, true, 30000, 5000, 3));
            SuccessOrQuit(otTcpConnectionSetKeepAlive(aConn, false, 0, 0, 0));
            SuccessOrQuit(otTcpConnectionSetRxWindowMax(aConn, 4096));
        }

        return ctx.mAction;
    }
};

static void TestPublicCApi(void)
{
    Core                    nexus;
    Node                   &server     = nexus.CreateNode();
    Node                   &client     = nexus.CreateNode();
    otInstance             *serverInst = &server.GetInstance();
    otInstance             *clientInst = &client.GetInstance();
    Ip6::Address            serverAddr;
    Ip6::Address            clientAddr;
    PublicCApiServerContext srvCtx;
    PublicCApiConnContext   srvConn;
    PublicCApiConnContext   cliConn;
    otTcpServerConfig       srvCfg;
    otTcpConnectConfig      cliCfg;
    otTcpServer            *serverHandle = nullptr;
    otTcpConnection        *connHandle   = nullptr;
    otTcpConnectionInfo     info;
    otMessage              *msg     = nullptr;
    uint16_t                written = 0;
    uint8_t                 readBuf[16];
    uint16_t                serverInitBufs;
    uint16_t                clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestPublicCApi");

    nexus.AdvanceTime(0);
    AddInfraAddress(server, kInfraServerAddr, serverAddr);
    AddInfraAddress(client, kInfraClientAddr, clientAddr);

    serverInitBufs = GetAllocatedBufferCount(server);
    clientInitBufs = GetAllocatedBufferCount(client);

    // 1. Null-argument validation across all C API entry points.
    ClearAllBytes(srvCfg);
    ClearAllBytes(cliCfg);
    VerifyOrQuit(otTcpServerListen(serverInst, nullptr, &serverHandle) == OT_ERROR_INVALID_ARGS);
    VerifyOrQuit(otTcpServerListen(serverInst, &srvCfg, nullptr) == OT_ERROR_INVALID_ARGS);
    VerifyOrQuit(otTcpConnectionConnect(clientInst, nullptr, &connHandle) == OT_ERROR_INVALID_ARGS);
    VerifyOrQuit(otTcpConnectionConnect(clientInst, &cliCfg, nullptr) == OT_ERROR_INVALID_ARGS);
    VerifyOrQuit(otTcpConnectionNewMessage(nullptr) == nullptr);
    VerifyOrQuit(otTcpConnectionSendMessage(nullptr, nullptr, 0) == OT_ERROR_INVALID_ARGS);
    written = 1;
    VerifyOrQuit(otTcpConnectionSend(nullptr, readBuf, sizeof(readBuf), 0, &written) == OT_ERROR_INVALID_ARGS);
    VerifyOrQuit(written == 0);
    VerifyOrQuit(otTcpConnectionGetRxMessage(nullptr) == nullptr);
    VerifyOrQuit(otTcpConnectionConsumeRx(nullptr, 1) == OT_ERROR_INVALID_ARGS);
    VerifyOrQuit(otTcpConnectionRead(nullptr, readBuf, sizeof(readBuf)) == 0);
    VerifyOrQuit(otTcpConnectionShutdownSend(nullptr) == OT_ERROR_INVALID_ARGS);
    VerifyOrQuit(otTcpConnectionSetNoDelay(nullptr, true) == OT_ERROR_INVALID_ARGS);
    VerifyOrQuit(otTcpConnectionSetKeepAlive(nullptr, true, 1000, 1000, 1) == OT_ERROR_INVALID_ARGS);
    VerifyOrQuit(otTcpConnectionSetRxWindowMax(nullptr, 1024) == OT_ERROR_INVALID_ARGS);
    VerifyOrQuit(otTcpConnectionGetInfo(nullptr, &info) == OT_ERROR_INVALID_ARGS);
    otTcpConnectionSetCallback(nullptr, nullptr, nullptr);
    otTcpConnectionClose(nullptr);
    otTcpConnectionAbort(nullptr);
    otTcpServerStop(nullptr);

    // 2. `otTcpNewMessage()` defaults to link security enabled + `OT_MESSAGE_PRIORITY_NORMAL` when `aSettings == NULL`.
    msg = otTcpNewMessage(clientInst, nullptr);
    VerifyOrQuit(msg != nullptr);
    VerifyOrQuit(otMessageIsLinkSecurityEnabled(msg));
    VerifyOrQuit(AsCoreType(msg).GetPriority() == Message::kPriorityNormal);
    otMessageFree(msg);

    {
        otMessageSettings customSettings = {false, OT_MESSAGE_PRIORITY_HIGH};
        otMessageSettings badSettings    = {true, 99};

        msg = otTcpNewMessage(clientInst, &customSettings);
        VerifyOrQuit(msg != nullptr);
        VerifyOrQuit(!otMessageIsLinkSecurityEnabled(msg));
        VerifyOrQuit(AsCoreType(msg).GetPriority() == Message::kPriorityHigh);
        otMessageFree(msg);

        VerifyOrQuit(otTcpNewMessage(clientInst, &badSettings) == nullptr);
    }

    // 3. Start TCP server via `otTcpServerListen()`.
    ClearAllBytes(srvCfg);
    srvCfg.mLocalAddr.mAddress = serverAddr;
    srvCfg.mLocalAddr.mPort    = kTestPort;
    srvCfg.mAcceptCallback     = PublicCApiServerContext::HandleAccept;
    srvCfg.mContext            = &srvCtx;
    srvCtx.mNextConn           = &srvConn;
    SuccessOrQuit(otTcpServerListen(serverInst, &srvCfg, &serverHandle));
    VerifyOrQuit(serverHandle != nullptr);

    // 4. Zero-initialized `otTcpConnectConfig` (`mMessageSettings == NULL`) preserves default secure/normal settings;
    //    `mInitialData` ownership is retained by caller on error and transferred on `OT_ERROR_NONE`.
    {
        std::vector<uint8_t> initPayload   = MakePattern(80, 0x1a);
        std::vector<uint8_t> msgPayload    = MakePattern(140, 0x2b);
        std::vector<uint8_t> bytePayload   = MakePattern(200, 0x3c);
        std::vector<uint8_t> expectedAtSrv = initPayload;
        otMessage           *oversized     = otTcpNewMessage(clientInst, nullptr);

        VerifyOrQuit(oversized != nullptr);
        SuccessOrQuit(otMessageAppend(oversized, initPayload.data(), static_cast<uint16_t>(initPayload.size())));

        ClearAllBytes(cliCfg);
        cliCfg.mPeerAddr.mAddress = serverAddr;
        cliCfg.mPeerAddr.mPort    = kTestPort;
        cliCfg.mMaxTxQueue        = 32;
        cliCfg.mInitialData       = oversized;
        VerifyOrQuit(otTcpConnectionConnect(clientInst, &cliCfg, &connHandle) == OT_ERROR_NO_BUFS);
        VerifyOrQuit(connHandle == nullptr);
        otMessageFree(oversized);

        cliConn.Reset();
        srvConn.Reset();
        cliConn.mUseByteRead = true;

        msg = otTcpNewMessage(clientInst, nullptr);
        VerifyOrQuit(msg != nullptr);
        SuccessOrQuit(otMessageAppend(msg, initPayload.data(), static_cast<uint16_t>(initPayload.size())));

        ClearAllBytes(cliCfg);
        cliCfg.mPeerAddr.mAddress = serverAddr;
        cliCfg.mPeerAddr.mPort    = kTestPort;
        cliCfg.mCallback          = PublicCApiConnContext::HandleEvent;
        cliCfg.mContext           = &cliConn;
        cliCfg.mInitialData       = msg;
        VerifyOrQuit(cliCfg.mMessageSettings == nullptr);

        SuccessOrQuit(otTcpConnectionConnect(clientInst, &cliCfg, &connHandle));
        VerifyOrQuit(connHandle != nullptr);
        cliConn.mConn = connHandle;
        VerifyOrQuit(AsCoreType(connHandle).GetMessageSettings().IsLinkSecurityEnabled());
        VerifyOrQuit(AsCoreType(connHandle).GetMessageSettings().GetPriority() == Message::kPriorityNormal);

        VerifyOrQuit(otTcpConnectionGetInfo(connHandle, nullptr) == OT_ERROR_INVALID_ARGS);
        VerifyOrQuit(otTcpConnectionSendMessage(connHandle, nullptr, 0) == OT_ERROR_INVALID_ARGS);

        {
            otMessage *errMsg = otTcpNewMessage(clientInst, nullptr);

            VerifyOrQuit(errMsg != nullptr);
            VerifyOrQuit(otTcpConnectionSendMessage(nullptr, errMsg, 0) == OT_ERROR_INVALID_ARGS);
            VerifyOrQuit(otTcpConnectionSendMessage(connHandle, errMsg, 1u << 5) == OT_ERROR_INVALID_ARGS);
            otMessageFree(errMsg);
        }

        nexus.AdvanceTime(20);
        VerifyOrQuit(cliConn.mConnectedCount == 1);
        VerifyOrQuit(srvConn.mConnectedCount == 1);

        msg = otTcpConnectionNewMessage(cliConn.mConn);
        VerifyOrQuit(msg != nullptr);
        VerifyOrQuit(otMessageIsLinkSecurityEnabled(msg));
        VerifyOrQuit(AsCoreType(msg).GetPriority() == Message::kPriorityNormal);
        SuccessOrQuit(otMessageAppend(msg, msgPayload.data(), static_cast<uint16_t>(msgPayload.size())));
        SuccessOrQuit(otTcpConnectionSendMessage(cliConn.mConn, msg, OT_TCP_SEND_MORE));

        SuccessOrQuit(otTcpConnectionSend(srvConn.mConn, bytePayload.data(), static_cast<uint16_t>(bytePayload.size()),
                                          0, &written));
        VerifyOrQuit(written == bytePayload.size());

        nexus.AdvanceTime(20);
        expectedAtSrv.insert(expectedAtSrv.end(), msgPayload.begin(), msgPayload.end());
        VerifyOrQuit(srvConn.mReceived == expectedAtSrv);
        VerifyOrQuit(cliConn.mReceived == bytePayload);

        SuccessOrQuit(otTcpConnectionShutdownSend(cliConn.mConn));
        nexus.AdvanceTime(20);
        VerifyOrQuit(cliConn.mDisconnectedCount == 1);
        VerifyOrQuit(cliConn.mLastReason == OT_TCP_DISCONNECT_REASON_CLOSED);
        VerifyOrQuit(srvConn.mDisconnectedCount == 1);
        VerifyOrQuit(srvConn.mLastReason == OT_TCP_DISCONNECT_REASON_CLOSED);
    }

    // 5. Explicit `otMessageSettings` pointer is copied on `otTcpConnectionConnect()` and invalid priority fails.
    {
        otMessageSettings settings = {false, 99};

        ClearAllBytes(cliCfg);
        cliCfg.mPeerAddr.mAddress = serverAddr;
        cliCfg.mPeerAddr.mPort    = kTestPort;
        cliCfg.mMessageSettings   = &settings;
        VerifyOrQuit(otTcpConnectionConnect(clientInst, &cliCfg, &connHandle) == OT_ERROR_INVALID_ARGS);
        VerifyOrQuit(connHandle == nullptr);

        cliConn.Reset();
        srvConn.Reset();
        settings.mLinkSecurityEnabled = false;
        settings.mPriority            = OT_MESSAGE_PRIORITY_HIGH;
        cliCfg.mCallback              = PublicCApiConnContext::HandleEvent;
        cliCfg.mContext               = &cliConn;
        SuccessOrQuit(otTcpConnectionConnect(clientInst, &cliCfg, &connHandle));
        cliConn.mConn = connHandle;

        // Mutating caller's local `settings` after return must not affect the connection.
        settings.mLinkSecurityEnabled = true;
        settings.mPriority            = OT_MESSAGE_PRIORITY_LOW;
        VerifyOrQuit(!AsCoreType(connHandle).GetMessageSettings().IsLinkSecurityEnabled());
        VerifyOrQuit(AsCoreType(connHandle).GetMessageSettings().GetPriority() == Message::kPriorityHigh);

        {
            std::vector<uint8_t> customPayload = MakePattern(96, 0x4d);
            std::vector<uint8_t> replyPayload  = MakePattern(64, 0x5e);

            msg = otTcpConnectionNewMessage(connHandle);
            VerifyOrQuit(msg != nullptr);
            VerifyOrQuit(!otMessageIsLinkSecurityEnabled(msg));
            VerifyOrQuit(AsCoreType(msg).GetPriority() == Message::kPriorityHigh);
            SuccessOrQuit(otMessageAppend(msg, customPayload.data(), static_cast<uint16_t>(customPayload.size())));

            nexus.AdvanceTime(10);
            VerifyOrQuit(cliConn.mConnectedCount == 1);
            VerifyOrQuit(srvConn.mConnectedCount == 1);

            SuccessOrQuit(otTcpConnectionSendMessage(cliConn.mConn, msg, 0));

            msg = otTcpConnectionNewMessage(srvConn.mConn);
            VerifyOrQuit(msg != nullptr);
            VerifyOrQuit(otMessageIsLinkSecurityEnabled(msg));
            VerifyOrQuit(AsCoreType(msg).GetPriority() == Message::kPriorityNormal);
            SuccessOrQuit(otMessageAppend(msg, replyPayload.data(), static_cast<uint16_t>(replyPayload.size())));
            SuccessOrQuit(otTcpConnectionSendMessage(srvConn.mConn, msg, 0));

            nexus.AdvanceTime(10);
            VerifyOrQuit(srvConn.mReceived == customPayload);
            VerifyOrQuit(cliConn.mReceived == replyPayload);
        }

        cliConn.mDetached = true;
        otTcpConnectionClose(cliConn.mConn);
        nexus.AdvanceTime(10);
        VerifyOrQuit(cliConn.mCallbacksAfter == 0);
        VerifyOrQuit(srvConn.mDisconnectedCount == 1);
        VerifyOrQuit(srvConn.mLastReason == OT_TCP_DISCONNECT_REASON_CLOSED);
    }

    // 6. Fire-and-forget `otTcpConnectionAbort()` and `otTcpServerStop()`.
    {
        cliConn.Reset();
        srvConn.Reset();
        ClearAllBytes(cliCfg);
        cliCfg.mPeerAddr.mAddress = serverAddr;
        cliCfg.mPeerAddr.mPort    = kTestPort;
        cliCfg.mCallback          = PublicCApiConnContext::HandleEvent;
        cliCfg.mContext           = &cliConn;
        SuccessOrQuit(otTcpConnectionConnect(clientInst, &cliCfg, &connHandle));
        cliConn.mConn = connHandle;
        nexus.AdvanceTime(10);

        cliConn.mDetached = true;
        otTcpConnectionAbort(cliConn.mConn);
        nexus.AdvanceTime(10);
        VerifyOrQuit(cliConn.mCallbacksAfter == 0);
        VerifyOrQuit(srvConn.mDisconnectedCount == 1);
        VerifyOrQuit(srvConn.mLastReason == OT_TCP_DISCONNECT_REASON_RESET);
    }

    otTcpServerStop(serverHandle);
    nexus.AdvanceTime(0);

    VerifyOrQuit(server.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(client.Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(server.Get<TcpService>().GetActiveServerCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(server) == serverInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(client) == clientInitBufs);
}

#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE && (OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0)

} // namespace Nexus
} // namespace ot

int main(void)
{
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE && (OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0)
    ot::Nexus::TestConnectListenAcceptRefuseAndInfo();
    ot::Nexus::TestMessageAndByteStreamApis();
    ot::Nexus::TestInitialDataBackpressureAndSendMore();
    ot::Nexus::TestFireAndForgetCloseAndAbort();
    ot::Nexus::TestReentrantCallbacks();
    ot::Nexus::TestPoolExhaustionAndReservedInternalSlots();
    ot::Nexus::TestNodeResetAndTeardown();
    ot::Nexus::TestPublicCApi();
#endif

    printf("All tests passed\n");
    return 0;
}
