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

#include "net/dns_client.hpp"
#include "net/tcp6_service.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

#if OPENTHREAD_CONFIG_DNS_CLIENT_ENABLE && OPENTHREAD_CONFIG_DNS_CLIENT_OVER_TCP_ENABLE &&                 \
    OPENTHREAD_CONFIG_DNS_CLIENT_SERVICE_DISCOVERY_ENABLE &&                                               \
    OPENTHREAD_CONFIG_DNS_CLIENT_ARBITRARY_RECORD_QUERY_ENABLE && OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE && \
    (OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0) && (OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS > 0)

using TcpService       = Ip6::TcpService;
using TcpConnection    = TcpService::Connection;
using TcpServer        = TcpService::Server;
using TcpConnectConfig = TcpService::ConnectConfig;
using TcpServerConfig  = TcpService::ServerConfig;
using TcpEvent         = TcpService::Event;
using TcpAcceptAction  = TcpService::AcceptAction;

static constexpr uint32_t kFormNetworkTime   = 13 * 1000;
static constexpr uint32_t kJoinNetworkTime   = 10 * 1000;
static constexpr uint16_t kDnsPortA          = 5353;
static constexpr uint16_t kDnsPortB          = 5354;
static constexpr uint16_t kUnboundPort       = 5399;
static constexpr uint16_t kExternalDummyPort = 15500;
static constexpr uint32_t kRecordTtl         = 3600;
static constexpr uint16_t kServicePort       = 49152;
static constexpr uint16_t kServicePriority   = 1;
static constexpr uint16_t kServiceWeight     = 2;

static const char kHostName[]        = "host.example.com.";
static const char kLargeHostName[]   = "large.example.com.";
static const char kMissingHostName[] = "missing.example.com.";
static const char kServiceName[]     = "_mesh._udp.example.com.";
static const char kInstanceLabel[]   = "svc1";
static const char kHostAddrStr[]     = "fd00:1234:5678::1";
static const char kHostAddr2Str[]    = "fd00:1234:5678::2";

static uint16_t GetAllocatedBufferCount(Node &aNode)
{
    aNode.Get<MessagePool>().ResetMaxUsedBufferCount();

    return aNode.Get<MessagePool>().GetMaxUsedBufferCount();
}

static Dns::Client::QueryConfig MakeTcpQueryConfig(const Ip6::Address &aServerAddr,
                                                   uint16_t            aPort    = kDnsPortA,
                                                   uint32_t            aTimeout = 2000,
                                                   uint8_t             aMaxTx   = 2)
{
    Dns::Client::QueryConfig config;

    config.Clear();
    AsCoreType(&config.mServerSockAddr.mAddress) = aServerAddr;
    config.mServerSockAddr.mPort                 = aPort;
    config.mResponseTimeout                      = aTimeout;
    config.mMaxTxAttempts                        = aMaxTx;
    config.mTransportProto                       = OT_DNS_TRANSPORT_TCP;

    return config;
}

static std::vector<uint8_t> FrameDnsMessage(const std::vector<uint8_t> &aDnsPayload)
{
    std::vector<uint8_t> framed;
    uint16_t             len = static_cast<uint16_t>(aDnsPayload.size());

    framed.reserve(sizeof(uint16_t) + len);
    framed.push_back(static_cast<uint8_t>(len >> 8));
    framed.push_back(static_cast<uint8_t>(len & 0xff));
    framed.insert(framed.end(), aDnsPayload.begin(), aDnsPayload.end());

    return framed;
}

static void SendBytes(Node &aNode, TcpConnection &aConn, const uint8_t *aData, uint16_t aLength)
{
    OwnedPtr<Message> message;

    SuccessOrQuit(aNode.Get<TcpService>().NewMessage(message));
    SuccessOrQuit(message->AppendBytes(aData, aLength));
    SuccessOrQuit(aConn.SendMessage(*message, /* aFlags */ 0));
    IgnoreReturnValue(message.Release());
}

struct MockTcpDnsServer
{
    enum Mode : uint8_t
    {
        kModeNormal,
        kModeHoldResponses,
        kModeCloseAfterResponse,
        kModeAbortOnQuery,
        kModeBlackhole,
        kModeZeroLengthFrame,
        kModeSendPartialOnly,
    };

    Node                             *mNode                  = nullptr;
    TcpServer                        *mServer                = nullptr;
    TcpConnection                    *mConn                  = nullptr;
    uint32_t                          mAcceptCount           = 0;
    uint32_t                          mQueryCount            = 0;
    uint32_t                          mDisconnectCount       = 0;
    Mode                              mMode                  = kModeNormal;
    bool                              mIncludeAdditionalAaaa = true;
    uint16_t                          mLargeAaaaCount        = 48;
    uint16_t                          mLargeTxtSize          = 640;
    uint16_t                          mPartialSendBytes      = 20;
    std::vector<uint8_t>              mRxBuffer;
    std::vector<std::vector<uint8_t>> mHeldResponses;

    void Start(Node &aNode, const Ip6::Address &aAddr, uint16_t aPort, bool aInternal = false)
    {
        TcpServerConfig config;

        mNode = &aNode;
        config.Clear();
        config.GetLocalAddr().SetAddress(aAddr);
        config.GetLocalAddr().SetPort(aPort);
        config.mAcceptCallback = HandleAccept;
        config.mContext        = this;

        if (aInternal)
        {
            SuccessOrQuit(aNode.Get<TcpService>().ListenInternal(config, mServer));
        }
        else
        {
            SuccessOrQuit(aNode.Get<TcpService>().Listen(config, mServer));
        }
    }

    void Stop(void)
    {
        if (mConn != nullptr)
        {
            mConn->Abort();
            mConn = nullptr;
        }

        if (mServer != nullptr)
        {
            mServer->Stop();
            mServer = nullptr;
        }

        mRxBuffer.clear();
        mHeldResponses.clear();
    }

    void CloseActiveConn(bool aAbort)
    {
        VerifyOrQuit(mConn != nullptr);

        if (aAbort)
        {
            mConn->Abort();
        }
        else
        {
            mConn->Close();
        }

        mConn = nullptr;
        mRxBuffer.clear();
    }

    static TcpAcceptAction HandleAccept(TcpServer *aServer, TcpConnection *aConn, const Ip6::SockAddr *, void *aContext)
    {
        OT_UNUSED_VARIABLE(aServer);
        return static_cast<MockTcpDnsServer *>(aContext)->OnAccept(*aConn);
    }

    TcpAcceptAction OnAccept(TcpConnection &aConn)
    {
        mAcceptCount++;

        if (mConn != nullptr)
        {
            mConn->Close();
        }

        mConn = &aConn;
        mRxBuffer.clear();
        aConn.SetCallback(HandleEvent, this);

        return TcpService::kAcceptActionAccept;
    }

    static void HandleEvent(TcpConnection *aConn, TcpEvent aEvent, void *aContext)
    {
        static_cast<MockTcpDnsServer *>(aContext)->OnEvent(*aConn, aEvent);
    }

    void OnEvent(TcpConnection &aConn, TcpEvent aEvent)
    {
        switch (aEvent)
        {
        case TcpService::kEventReceive:
            OnReceive(aConn);
            break;

        case TcpService::kEventPeerClosed:
            aConn.Close();
            if (mConn == &aConn)
            {
                mConn = nullptr;
            }
            break;

        case TcpService::kEventDisconnected:
            mDisconnectCount++;
            if (mConn == &aConn)
            {
                mConn = nullptr;
            }
            break;

        case TcpService::kEventConnected:
        case TcpService::kEventSendReady:
            break;
        }
    }

    void OnReceive(TcpConnection &aConn)
    {
        uint8_t  buf[256];
        uint16_t n;

        while ((n = aConn.Read(buf, sizeof(buf))) > 0)
        {
            mRxBuffer.insert(mRxBuffer.end(), buf, buf + n);
        }

        while (mRxBuffer.size() >= sizeof(uint16_t))
        {
            uint16_t frameLen = static_cast<uint16_t>((static_cast<uint16_t>(mRxBuffer[0]) << 8) | mRxBuffer[1]);

            if (mRxBuffer.size() < sizeof(uint16_t) + frameLen)
            {
                break;
            }

            std::vector<uint8_t> queryBytes(mRxBuffer.begin() + sizeof(uint16_t),
                                            mRxBuffer.begin() + sizeof(uint16_t) + frameLen);
            mRxBuffer.erase(mRxBuffer.begin(), mRxBuffer.begin() + sizeof(uint16_t) + frameLen);

            mQueryCount++;
            HandleQuery(aConn, queryBytes);

            if (mConn != &aConn)
            {
                break;
            }
        }
    }

    std::vector<uint8_t> BuildDnsResponse(const std::vector<uint8_t> &aQueryBytes)
    {
        OwnedPtr<Message> queryMsg;
        OwnedPtr<Message> respMsg;
        Dns::Header       queryHeader;
        Dns::Header       respHeader;
        uint16_t          offset = 0;
        Dns::Name::Buffer qName;
        Dns::Question     q1;
        Dns::Question     q2;
        uint16_t          qCount;
        uint16_t          answerCount     = 0;
        uint16_t          additionalCount = 0;

        SuccessOrQuit(mNode->Get<TcpService>().NewMessage(queryMsg));
        SuccessOrQuit(queryMsg->AppendBytes(aQueryBytes.data(), static_cast<uint16_t>(aQueryBytes.size())));

        SuccessOrQuit(queryMsg->Read(offset, queryHeader));
        offset += sizeof(Dns::Header);

        qCount = queryHeader.GetQuestionCount();
        VerifyOrQuit((qCount == 1) || (qCount == 2));

        SuccessOrQuit(Dns::Name::ReadName(*queryMsg, offset, qName));
        SuccessOrQuit(queryMsg->Read(offset, q1));
        offset += sizeof(Dns::Question);

        if (qCount == 2)
        {
            Dns::Name::Buffer qName2;

            SuccessOrQuit(Dns::Name::ReadName(*queryMsg, offset, qName2));
            SuccessOrQuit(queryMsg->Read(offset, q2));
            offset += sizeof(Dns::Question);
        }

        SuccessOrQuit(mNode->Get<TcpService>().NewMessage(respMsg));

        respHeader.SetMessageId(queryHeader.GetMessageId());
        respHeader.SetType(Dns::Header::kTypeResponse);
        respHeader.SetQueryType(Dns::Header::kQueryTypeStandard);
        respHeader.SetQuestionCount(qCount);

        if (StringMatch(qName, kMissingHostName, kStringCaseInsensitiveMatch))
        {
            respHeader.SetResponseCode(Dns::Header::kResponseNameError);
            SuccessOrQuit(respMsg->Append(respHeader));
            SuccessOrQuit(Dns::Name::AppendName(qName, *respMsg));
            SuccessOrQuit(respMsg->Append(q1));
        }
        else
        {
            respHeader.SetResponseCode(Dns::Header::kResponseSuccess);
            SuccessOrQuit(respMsg->Append(respHeader));

            SuccessOrQuit(Dns::Name::AppendName(qName, *respMsg));
            SuccessOrQuit(respMsg->Append(q1));

            if (qCount == 2)
            {
                SuccessOrQuit(Dns::Name::AppendName(qName, *respMsg));
                SuccessOrQuit(respMsg->Append(q2));
            }

            if (q1.GetType() == Dns::ResourceRecord::kTypeAaaa)
            {
                if (StringMatch(qName, kLargeHostName, kStringCaseInsensitiveMatch))
                {
                    for (uint16_t i = 0; i < mLargeAaaaCount; i++)
                    {
                        Dns::AaaaRecord aaaa;
                        Ip6::Address    addr;

                        SuccessOrQuit(addr.FromString("fd00:beef::0"));
                        addr.mFields.m16[7] = BigEndian::HostSwap16(static_cast<uint16_t>(i + 1));

                        SuccessOrQuit(Dns::Name::AppendName(qName, *respMsg));
                        aaaa.Init();
                        aaaa.SetTtl(kRecordTtl);
                        aaaa.SetAddress(addr);
                        SuccessOrQuit(respMsg->Append(aaaa));
                        answerCount++;
                    }
                }
                else
                {
                    const char *addrs[2] = {kHostAddrStr, kHostAddr2Str};

                    for (const char *addrStr : addrs)
                    {
                        Dns::AaaaRecord aaaa;
                        Ip6::Address    addr;

                        SuccessOrQuit(addr.FromString(addrStr));
                        SuccessOrQuit(Dns::Name::AppendName(qName, *respMsg));
                        aaaa.Init();
                        aaaa.SetTtl(kRecordTtl);
                        aaaa.SetAddress(addr);
                        SuccessOrQuit(respMsg->Append(aaaa));
                        answerCount++;
                    }
                }
            }
            else if (q1.GetType() == Dns::ResourceRecord::kTypeSrv)
            {
                Dns::SrvRecord srv;
                uint16_t       srvOffset;
                uint16_t       rdataStart;

                SuccessOrQuit(Dns::Name::AppendName(qName, *respMsg));
                srv.Init();
                srv.SetTtl(kRecordTtl);
                srv.SetPriority(kServicePriority);
                srv.SetWeight(kServiceWeight);
                srv.SetPort(kServicePort);
                srvOffset = respMsg->GetLength();
                SuccessOrQuit(respMsg->Append(srv));
                rdataStart = respMsg->GetLength();
                SuccessOrQuit(Dns::Name::AppendName(kHostName, *respMsg));
                srv.SetLength(respMsg->GetLength() - rdataStart + sizeof(Dns::SrvRecord) - sizeof(Dns::ResourceRecord));
                respMsg->Write(srvOffset, srv);
                answerCount++;

                if (qCount == 2)
                {
                    static const uint8_t kTxtBytes[] = {5, 'k', '1', '=', 'v', '1'};
                    Dns::TxtRecord       txt;

                    SuccessOrQuit(Dns::Name::AppendName(qName, *respMsg));
                    txt.Init();
                    txt.SetTtl(kRecordTtl);
                    txt.SetLength(sizeof(kTxtBytes));
                    SuccessOrQuit(respMsg->Append(txt));
                    SuccessOrQuit(respMsg->AppendBytes(kTxtBytes, sizeof(kTxtBytes)));
                    answerCount++;
                }

                if (mIncludeAdditionalAaaa)
                {
                    Dns::AaaaRecord aaaa;
                    Ip6::Address    addr;

                    SuccessOrQuit(addr.FromString(kHostAddrStr));
                    SuccessOrQuit(Dns::Name::AppendName(kHostName, *respMsg));
                    aaaa.Init();
                    aaaa.SetTtl(kRecordTtl);
                    aaaa.SetAddress(addr);
                    SuccessOrQuit(respMsg->Append(aaaa));
                    additionalCount++;
                }
            }
            else if (q1.GetType() == Dns::ResourceRecord::kTypeTxt)
            {
                Dns::TxtRecord txt;

                SuccessOrQuit(Dns::Name::AppendName(qName, *respMsg));
                txt.Init();
                txt.SetTtl(kRecordTtl);

                if (StringMatch(qName, kLargeHostName, kStringCaseInsensitiveMatch))
                {
                    std::vector<uint8_t> txtPayload;
                    uint16_t             remaining = mLargeTxtSize;

                    while (remaining > 0)
                    {
                        uint8_t entryLen = static_cast<uint8_t>(Min<uint16_t>(remaining - 1, 60));

                        txtPayload.push_back(entryLen);

                        for (uint8_t j = 0; j < entryLen; j++)
                        {
                            txtPayload.push_back(static_cast<uint8_t>('a' + ((j + remaining) % 26)));
                        }

                        remaining -= static_cast<uint16_t>(entryLen + 1);
                    }

                    txt.SetLength(static_cast<uint16_t>(txtPayload.size()));
                    SuccessOrQuit(respMsg->Append(txt));
                    SuccessOrQuit(respMsg->AppendBytes(txtPayload.data(), static_cast<uint16_t>(txtPayload.size())));
                }
                else
                {
                    static const uint8_t kTxtBytes[] = {5, 'k', '1', '=', 'v', '1'};

                    txt.SetLength(sizeof(kTxtBytes));
                    SuccessOrQuit(respMsg->Append(txt));
                    SuccessOrQuit(respMsg->AppendBytes(kTxtBytes, sizeof(kTxtBytes)));
                }

                answerCount++;
            }

            respHeader.SetAnswerCount(answerCount);
            respHeader.SetAdditionalRecordCount(additionalCount);
            respMsg->Write(0, respHeader);
        }

        std::vector<uint8_t> out(respMsg->GetLength());
        VerifyOrQuit(respMsg->ReadBytes(0, out.data(), respMsg->GetLength()) == respMsg->GetLength());

        return out;
    }

    void HandleQuery(TcpConnection &aConn, const std::vector<uint8_t> &aQueryBytes)
    {
        switch (mMode)
        {
        case kModeNormal:
        {
            std::vector<uint8_t> framed = FrameDnsMessage(BuildDnsResponse(aQueryBytes));

            SendBytes(*mNode, aConn, framed.data(), static_cast<uint16_t>(framed.size()));
            break;
        }

        case kModeHoldResponses:
            mHeldResponses.push_back(FrameDnsMessage(BuildDnsResponse(aQueryBytes)));
            break;

        case kModeCloseAfterResponse:
        {
            std::vector<uint8_t> framed = FrameDnsMessage(BuildDnsResponse(aQueryBytes));

            SendBytes(*mNode, aConn, framed.data(), static_cast<uint16_t>(framed.size()));
            aConn.Close();
            if (mConn == &aConn)
            {
                mConn = nullptr;
            }
            break;
        }

        case kModeAbortOnQuery:
            aConn.Abort();
            if (mConn == &aConn)
            {
                mConn = nullptr;
            }
            break;

        case kModeBlackhole:
            break;

        case kModeZeroLengthFrame:
        {
            static const uint8_t kZeroFrame[2] = {0, 0};

            SendBytes(*mNode, aConn, kZeroFrame, sizeof(kZeroFrame));
            break;
        }

        case kModeSendPartialOnly:
        {
            std::vector<uint8_t> framed = FrameDnsMessage(BuildDnsResponse(aQueryBytes));
            uint16_t             toSend = Min<uint16_t>(mPartialSendBytes, static_cast<uint16_t>(framed.size()) - 1);

            SendBytes(*mNode, aConn, framed.data(), toSend);
            break;
        }
        }
    }

    void FlushHeldCoalesced(void)
    {
        std::vector<uint8_t> combined;

        VerifyOrQuit(mConn != nullptr);

        for (const std::vector<uint8_t> &resp : mHeldResponses)
        {
            combined.insert(combined.end(), resp.begin(), resp.end());
        }

        mHeldResponses.clear();
        SendBytes(*mNode, *mConn, combined.data(), static_cast<uint16_t>(combined.size()));
    }
};

struct AddressResult
{
    uint32_t                  mCallCount = 0;
    Error                     mError     = kErrorNone;
    std::vector<Ip6::Address> mAddresses;

    void Reset(void)
    {
        mCallCount = 0;
        mError     = kErrorNone;
        mAddresses.clear();
    }

    static void HandleResponse(otError aError, const otDnsAddressResponse *aResponse, void *aContext)
    {
        AddressResult                      &self     = *static_cast<AddressResult *>(aContext);
        const Dns::Client::AddressResponse &response = AsCoreType(aResponse);

        self.mCallCount++;
        self.mError = aError;

        if (aError == kErrorNone)
        {
            for (uint16_t i = 0;; i++)
            {
                Ip6::Address addr;
                uint32_t     ttl;
                Error        err = response.GetAddress(i, addr, ttl);

                if (err == kErrorNotFound)
                {
                    break;
                }

                SuccessOrQuit(err);
                VerifyOrQuit(ttl == kRecordTtl);
                self.mAddresses.push_back(addr);
            }
        }
    }
};

struct ServiceResult
{
    uint32_t                 mCallCount = 0;
    Error                    mError     = kErrorNone;
    Dns::Client::ServiceInfo mInfo      = {};
    char                     mHostName[Dns::Name::kMaxNameSize];
    uint8_t                  mTxtData[128];

    void Reset(void)
    {
        mCallCount = 0;
        mError     = kErrorNone;
        ClearAllBytes(mInfo);
        ClearAllBytes(mHostName);
        ClearAllBytes(mTxtData);
        mInfo.mHostNameBuffer     = mHostName;
        mInfo.mHostNameBufferSize = sizeof(mHostName);
        mInfo.mTxtData            = mTxtData;
        mInfo.mTxtDataSize        = sizeof(mTxtData);
    }

    static void HandleResponse(otError aError, const otDnsServiceResponse *aResponse, void *aContext)
    {
        ServiceResult                      &self     = *static_cast<ServiceResult *>(aContext);
        const Dns::Client::ServiceResponse &response = AsCoreType(aResponse);

        self.mCallCount++;
        self.mError = aError;

        if (aError == kErrorNone)
        {
            SuccessOrQuit(response.GetServiceInfo(self.mInfo));
        }
    }
};

struct RecordResult
{
    uint32_t             mCallCount = 0;
    Error                mError     = kErrorNone;
    uint16_t             mRecordLen = 0;
    std::vector<uint8_t> mData;

    void Reset(void)
    {
        mCallCount = 0;
        mError     = kErrorNone;
        mRecordLen = 0;
        mData.clear();
    }

    static void HandleResponse(otError aError, const otDnsRecordResponse *aResponse, void *aContext)
    {
        RecordResult                      &self     = *static_cast<RecordResult *>(aContext);
        const Dns::Client::RecordResponse &response = AsCoreType(aResponse);

        self.mCallCount++;
        self.mError = aError;

        if (aError == kErrorNone)
        {
            Dns::Client::RecordInfo info;
            char                    nameBuf[Dns::Name::kMaxNameSize];
            uint8_t                 dataBuf[1024];

            ClearAllBytes(info);
            info.mNameBuffer     = nameBuf;
            info.mNameBufferSize = sizeof(nameBuf);
            info.mDataBuffer     = dataBuf;
            info.mDataBufferSize = sizeof(dataBuf);

            SuccessOrQuit(response.GetRecordInfo(/* aIndex */ 0, info));
            self.mRecordLen = info.mRecordLength;
            self.mData.assign(dataBuf, dataBuf + info.mDataBufferSize);
        }
    }
};

static void SetupTwoNodeNetwork(Core &aNexus, Node *&aServerNode, Node *&aClientNode)
{
    aServerNode = &aNexus.CreateNode();
    aClientNode = &aNexus.CreateNode();

    aServerNode->SetName("SERVER");
    aClientNode->SetName("CLIENT");

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    aServerNode->Form();
    aNexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(aServerNode->Get<Mle::Mle>().IsLeader());

    aClientNode->Join(*aServerNode, Node::kAsFed);
    aNexus.AdvanceTime(kJoinNetworkTime);
    VerifyOrQuit(aClientNode->Get<Mle::Mle>().IsAttached());
}

void TestBasicAaaaSrvTxtQueries(void)
{
    Core             nexus;
    Node            *serverNode;
    Node            *clientNode;
    MockTcpDnsServer dnsServer;
    Ip6::Address     serverAddr;
    Ip6::Address     expectedAddr1;
    Ip6::Address     expectedAddr2;
    uint16_t         serverInitBufs;
    uint16_t         clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestBasicAaaaSrvTxtQueries");

    SetupTwoNodeNetwork(nexus, serverNode, clientNode);

    serverAddr = serverNode->Get<Mle::Mle>().GetMeshLocalEid();
    SuccessOrQuit(expectedAddr1.FromString(kHostAddrStr));
    SuccessOrQuit(expectedAddr2.FromString(kHostAddr2Str));

    serverInitBufs = GetAllocatedBufferCount(*serverNode);
    clientInitBufs = GetAllocatedBufferCount(*clientNode);

    dnsServer.Start(*serverNode, serverAddr, kDnsPortA);

    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        AddressResult            result;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(result.mAddresses.size() == 2);
        VerifyOrQuit(result.mAddresses[0] == expectedAddr1);
        VerifyOrQuit(result.mAddresses[1] == expectedAddr2);
    }

    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        AddressResult            result;

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kMissingHostName, AddressResult::HandleResponse,
                                                                    &result, &config));
        nexus.AdvanceTime(1000);

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNotFound);
    }

    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        ServiceResult            result;

        result.Reset();
        config.mServiceMode = OT_DNS_SERVICE_MODE_SRV_TXT;

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveService(kInstanceLabel, kServiceName,
                                                                    ServiceResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(result.mInfo.mPort == kServicePort);
        VerifyOrQuit(result.mInfo.mPriority == kServicePriority);
        VerifyOrQuit(result.mInfo.mWeight == kServiceWeight);
        VerifyOrQuit(StringMatch(result.mHostName, kHostName, kStringCaseInsensitiveMatch));
        VerifyOrQuit(AsCoreType(&result.mInfo.mHostAddress) == expectedAddr1);
        VerifyOrQuit(result.mInfo.mTxtDataSize == 6);
    }

    dnsServer.CloseActiveConn(/* aAbort */ false);
    nexus.AdvanceTime(500);
    VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);

    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        ServiceResult            result;

        result.Reset();
        config.mServiceMode = OT_DNS_SERVICE_MODE_SRV_TXT_SEPARATE;

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveService(kInstanceLabel, kServiceName,
                                                                    ServiceResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(result.mInfo.mPort == kServicePort);
        VerifyOrQuit(result.mInfo.mTxtDataSize == 6);
    }

    dnsServer.mIncludeAdditionalAaaa = false;
    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        ServiceResult            result;

        result.Reset();
        config.mServiceMode = OT_DNS_SERVICE_MODE_SRV;

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveServiceAndHostAddress(
            kInstanceLabel, kServiceName, ServiceResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(result.mInfo.mPort == kServicePort);
        VerifyOrQuit(AsCoreType(&result.mInfo.mHostAddress) == expectedAddr1);
    }

    nexus.AdvanceTime(12 * 1000);
    dnsServer.Stop();
    nexus.AdvanceTime(500);

    VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(serverNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(*clientNode) == clientInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(*serverNode) == serverInitBufs);
}

void TestLargeResponseAndChunkedDelivery(void)
{
    Core             nexus;
    Node            *serverNode;
    Node            *clientNode;
    MockTcpDnsServer dnsServer;
    Ip6::Address     serverAddr;
    uint16_t         serverInitBufs;
    uint16_t         clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestLargeResponseAndChunkedDelivery");

    SetupTwoNodeNetwork(nexus, serverNode, clientNode);

    serverAddr     = serverNode->Get<Mle::Mle>().GetMeshLocalEid();
    serverInitBufs = GetAllocatedBufferCount(*serverNode);
    clientInitBufs = GetAllocatedBufferCount(*clientNode);

    dnsServer.Start(*serverNode, serverAddr, kDnsPortA);
    dnsServer.mMode           = MockTcpDnsServer::kModeHoldResponses;
    dnsServer.mLargeAaaaCount = 48;

    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr, kDnsPortA, /* aTimeout */ 10000, 1);
        AddressResult            result;
        std::vector<uint8_t>     framed;
        size_t                   offset;

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kLargeHostName, AddressResult::HandleResponse,
                                                                    &result, &config));
        nexus.AdvanceTime(500);

        VerifyOrQuit(dnsServer.mHeldResponses.size() == 1);
        VerifyOrQuit(dnsServer.mConn != nullptr);

        framed = dnsServer.mHeldResponses[0];
        dnsServer.mHeldResponses.clear();

        VerifyOrQuit(framed.size() > 1500);

        SendBytes(*serverNode, *dnsServer.mConn, &framed[0], 1);
        nexus.AdvanceTime(100);
        VerifyOrQuit(result.mCallCount == 0);

        SendBytes(*serverNode, *dnsServer.mConn, &framed[1], 1);
        nexus.AdvanceTime(100);
        VerifyOrQuit(result.mCallCount == 0);

        offset = 2;

        while (offset < framed.size())
        {
            uint16_t chunk = static_cast<uint16_t>(Min<size_t>(37, framed.size() - offset));

            SendBytes(*serverNode, *dnsServer.mConn, &framed[offset], chunk);
            offset += chunk;
            nexus.AdvanceTime(50);

            if (offset < framed.size())
            {
                VerifyOrQuit(result.mCallCount == 0);
            }
        }

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(result.mAddresses.size() == dnsServer.mLargeAaaaCount);

        for (uint16_t i = 0; i < dnsServer.mLargeAaaaCount; i++)
        {
            Ip6::Address expected;

            SuccessOrQuit(expected.FromString("fd00:beef::0"));
            expected.mFields.m16[7] = BigEndian::HostSwap16(static_cast<uint16_t>(i + 1));
            VerifyOrQuit(result.mAddresses[i] == expected);
        }
    }

    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr, kDnsPortA, /* aTimeout */ 10000, 1);
        RecordResult             result;
        std::vector<uint8_t>     framed;
        size_t                   offset = 0;

        SuccessOrQuit(clientNode->Get<Dns::Client>().QueryRecord(Dns::ResourceRecord::kTypeTxt, nullptr, kLargeHostName,
                                                                 RecordResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(500);

        VerifyOrQuit(dnsServer.mHeldResponses.size() == 1);
        framed = dnsServer.mHeldResponses[0];
        dnsServer.mHeldResponses.clear();

        VerifyOrQuit(framed.size() > 600);

        while (offset < framed.size())
        {
            uint16_t chunk = static_cast<uint16_t>(Min<size_t>(29, framed.size() - offset));

            SendBytes(*serverNode, *dnsServer.mConn, &framed[offset], chunk);
            offset += chunk;
            nexus.AdvanceTime(50);
        }

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(result.mRecordLen > 512);
        VerifyOrQuit(result.mData.size() == result.mRecordLen);
        VerifyOrQuit(dnsServer.mAcceptCount == 1);
    }

    nexus.AdvanceTime(12 * 1000);
    dnsServer.Stop();
    nexus.AdvanceTime(500);

    VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(serverNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(*clientNode) == clientInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(*serverNode) == serverInitBufs);
}

void TestSequentialReusePipeliningAndIdleTimeout(void)
{
    Core             nexus;
    Node            *serverNode;
    Node            *clientNode;
    MockTcpDnsServer dnsServer;
    Ip6::Address     serverAddr;
    uint16_t         serverInitBufs;
    uint16_t         clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestSequentialReusePipeliningAndIdleTimeout");

    SetupTwoNodeNetwork(nexus, serverNode, clientNode);

    serverAddr     = serverNode->Get<Mle::Mle>().GetMeshLocalEid();
    serverInitBufs = GetAllocatedBufferCount(*serverNode);
    clientInitBufs = GetAllocatedBufferCount(*clientNode);

    dnsServer.Start(*serverNode, serverAddr, kDnsPortA);

    for (uint8_t i = 0; i < 3; i++)
    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        AddressResult            result;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(dnsServer.mAcceptCount == 1);
        VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 1);
    }

    dnsServer.mMode = MockTcpDnsServer::kModeHoldResponses;
    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        AddressResult            result1;
        AddressResult            result2;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result1, &config));
        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kMissingHostName, AddressResult::HandleResponse,
                                                                    &result2, &config));
        nexus.AdvanceTime(500);

        VerifyOrQuit(dnsServer.mHeldResponses.size() == 2);
        dnsServer.FlushHeldCoalesced();
        nexus.AdvanceTime(500);

        VerifyOrQuit(result1.mCallCount == 1);
        VerifyOrQuit(result1.mError == kErrorNone);
        VerifyOrQuit(result2.mCallCount == 1);
        VerifyOrQuit(result2.mError == kErrorNotFound);
        VerifyOrQuit(dnsServer.mAcceptCount == 1);
    }

    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        AddressResult            result1;
        AddressResult            result2;
        std::vector<uint8_t>     firstChunk;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result1, &config));
        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result2, &config));
        nexus.AdvanceTime(500);

        VerifyOrQuit(dnsServer.mHeldResponses.size() == 2);
        firstChunk = dnsServer.mHeldResponses[0];
        firstChunk.push_back(dnsServer.mHeldResponses[1][0]);

        SendBytes(*serverNode, *dnsServer.mConn, firstChunk.data(), static_cast<uint16_t>(firstChunk.size()));
        nexus.AdvanceTime(200);

        VerifyOrQuit(result1.mCallCount == 1);
        VerifyOrQuit(result1.mError == kErrorNone);
        VerifyOrQuit(result2.mCallCount == 0);

        SendBytes(*serverNode, *dnsServer.mConn, &dnsServer.mHeldResponses[1][1],
                  static_cast<uint16_t>(dnsServer.mHeldResponses[1].size() - 1));
        dnsServer.mHeldResponses.clear();
        nexus.AdvanceTime(200);

        VerifyOrQuit(result2.mCallCount == 1);
        VerifyOrQuit(result2.mError == kErrorNone);
        VerifyOrQuit(dnsServer.mAcceptCount == 1);
    }

    dnsServer.mMode = MockTcpDnsServer::kModeNormal;
    nexus.AdvanceTime(9 * 1000);
    VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 1);

    nexus.AdvanceTime(2 * 1000);
    VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(serverNode->Get<TcpService>().GetActiveConnectionCount() == 0);

    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        AddressResult            result;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(dnsServer.mAcceptCount == 2);
    }

    nexus.AdvanceTime(12 * 1000);
    dnsServer.Stop();
    nexus.AdvanceTime(500);

    VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(serverNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(*clientNode) == clientInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(*serverNode) == serverInitBufs);
}

void TestServerSwitching(void)
{
    Core             nexus;
    Node            *serverNode;
    Node            *clientNode;
    MockTcpDnsServer serverA;
    MockTcpDnsServer serverB;
    Ip6::Address     serverAddr;
    uint16_t         serverInitBufs;
    uint16_t         clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestServerSwitching");

    SetupTwoNodeNetwork(nexus, serverNode, clientNode);

    serverAddr     = serverNode->Get<Mle::Mle>().GetMeshLocalEid();
    serverInitBufs = GetAllocatedBufferCount(*serverNode);
    clientInitBufs = GetAllocatedBufferCount(*clientNode);

    serverA.Start(*serverNode, serverAddr, kDnsPortA);
    serverB.Start(*serverNode, serverAddr, kDnsPortB);

    {
        Dns::Client::QueryConfig configA = MakeTcpQueryConfig(serverAddr, kDnsPortA);
        AddressResult            resultA;

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &resultA,
                                                                    &configA));
        nexus.AdvanceTime(1000);

        VerifyOrQuit(resultA.mCallCount == 1);
        VerifyOrQuit(resultA.mError == kErrorNone);
        VerifyOrQuit(serverA.mAcceptCount == 1);
    }

    {
        Dns::Client::QueryConfig configB = MakeTcpQueryConfig(serverAddr, kDnsPortB);
        AddressResult            resultB;

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &resultB,
                                                                    &configB));
        nexus.AdvanceTime(1000);

        VerifyOrQuit(resultB.mCallCount == 1);
        VerifyOrQuit(resultB.mError == kErrorNone);
        VerifyOrQuit(serverB.mAcceptCount == 1);
        VerifyOrQuit(serverA.mDisconnectCount == 1);
    }

    serverB.mMode = MockTcpDnsServer::kModeHoldResponses;
    {
        Dns::Client::QueryConfig configA = MakeTcpQueryConfig(serverAddr, kDnsPortA);
        Dns::Client::QueryConfig configB = MakeTcpQueryConfig(serverAddr, kDnsPortB);
        AddressResult            resultB;
        AddressResult            resultA;

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &resultB,
                                                                    &configB));
        nexus.AdvanceTime(500);
        VerifyOrQuit(serverB.mHeldResponses.size() == 1);

        VerifyOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &resultA,
                                                                   &configA) == kErrorFailed);
        VerifyOrQuit(resultA.mCallCount == 0);

        serverB.FlushHeldCoalesced();
        nexus.AdvanceTime(500);
        VerifyOrQuit(resultB.mCallCount == 1);
        VerifyOrQuit(resultB.mError == kErrorNone);
    }

    serverB.mMode = MockTcpDnsServer::kModeNormal;
    serverA.mMode = MockTcpDnsServer::kModeHoldResponses;
    nexus.AdvanceTime(12 * 1000);
    VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    {
        struct SwitchOnCallback
        {
            Node                    *mClientNode = nullptr;
            Dns::Client::QueryConfig mConfigB    = {};
            AddressResult            mResultB;
            uint32_t                 mCountA = 0;
            Error                    mErrorA = kErrorNone;

            static void HandleA(otError aError, const otDnsAddressResponse *, void *aContext)
            {
                SwitchOnCallback &self = *static_cast<SwitchOnCallback *>(aContext);

                self.mCountA++;
                self.mErrorA = aError;
                SuccessOrQuit(self.mClientNode->Get<Dns::Client>().ResolveAddress(
                    kMissingHostName, AddressResult::HandleResponse, &self.mResultB, &self.mConfigB));
            }
        };

        Dns::Client::QueryConfig configA = MakeTcpQueryConfig(serverAddr, kDnsPortA);
        SwitchOnCallback         ctx;
        std::vector<uint8_t>     combined;

        ctx.mClientNode = clientNode;
        ctx.mConfigB    = MakeTcpQueryConfig(serverAddr, kDnsPortB);

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, SwitchOnCallback::HandleA, &ctx, &configA));
        nexus.AdvanceTime(500);
        VerifyOrQuit(serverA.mHeldResponses.size() == 1);

        combined = serverA.mHeldResponses[0];
        combined.insert(combined.end(), serverA.mHeldResponses[0].begin(), serverA.mHeldResponses[0].end());
        serverA.mHeldResponses.clear();

        SendBytes(*serverNode, *serverA.mConn, combined.data(), static_cast<uint16_t>(combined.size()));
        serverA.CloseActiveConn(/* aAbort */ false);
        nexus.AdvanceTime(1000);

        VerifyOrQuit(ctx.mCountA == 1);
        VerifyOrQuit(ctx.mErrorA == kErrorNone);
        VerifyOrQuit(ctx.mResultB.mCallCount == 1);
        VerifyOrQuit(ctx.mResultB.mError == kErrorNotFound);
    }

    nexus.AdvanceTime(12 * 1000);
    serverA.Stop();
    serverB.Stop();
    nexus.AdvanceTime(500);

    VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(serverNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(*clientNode) == clientInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(*serverNode) == serverInitBufs);
}

void TestPeerCloseResetRefusedMalformedAndReconnect(void)
{
    Core             nexus;
    Node            *serverNode;
    Node            *clientNode;
    MockTcpDnsServer dnsServer;
    Ip6::Address     serverAddr;
    uint16_t         serverInitBufs;
    uint16_t         clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestPeerCloseResetRefusedMalformedAndReconnect");

    SetupTwoNodeNetwork(nexus, serverNode, clientNode);

    serverAddr     = serverNode->Get<Mle::Mle>().GetMeshLocalEid();
    serverInitBufs = GetAllocatedBufferCount(*serverNode);
    clientInitBufs = GetAllocatedBufferCount(*clientNode);

    dnsServer.Start(*serverNode, serverAddr, kDnsPortA);

    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        AddressResult            result;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);
        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(dnsServer.mAcceptCount == 1);

        dnsServer.CloseActiveConn(/* aAbort */ false);
        nexus.AdvanceTime(500);
        VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);

        result.Reset();
        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);
        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(dnsServer.mAcceptCount == 2);
    }

    dnsServer.mMode = MockTcpDnsServer::kModeCloseAfterResponse;
    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        AddressResult            result;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);
        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);

        dnsServer.mMode = MockTcpDnsServer::kModeNormal;
        result.Reset();
        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);
        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(dnsServer.mAcceptCount == 3);
    }

    dnsServer.mMode = MockTcpDnsServer::kModeAbortOnQuery;
    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        AddressResult            result;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);
        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorAbort);
        VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);

        dnsServer.mMode = MockTcpDnsServer::kModeNormal;
        result.Reset();
        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);
        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(dnsServer.mAcceptCount == 4);
    }

    dnsServer.CloseActiveConn(/* aAbort */ false);
    nexus.AdvanceTime(500);
    {
        Dns::Client::QueryConfig badConfig  = MakeTcpQueryConfig(serverAddr, kUnboundPort);
        Dns::Client::QueryConfig goodConfig = MakeTcpQueryConfig(serverAddr, kDnsPortA);
        AddressResult            result;

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result,
                                                                    &badConfig));
        nexus.AdvanceTime(1000);
        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorAbort);
        VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);

        result.Reset();
        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result,
                                                                    &goodConfig));
        nexus.AdvanceTime(1000);
        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(dnsServer.mAcceptCount == 5);
    }

    dnsServer.mMode = MockTcpDnsServer::kModeZeroLengthFrame;
    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        AddressResult            result;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);
        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorAbort);
        VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);

        dnsServer.mMode = MockTcpDnsServer::kModeNormal;
        result.Reset();
        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(1000);
        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);
        VerifyOrQuit(dnsServer.mAcceptCount == 6);
    }

    nexus.AdvanceTime(12 * 1000);
    dnsServer.Stop();
    nexus.AdvanceTime(500);

    VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(serverNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(*clientNode) == clientInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(*serverNode) == serverInitBufs);
}

struct ReentrantRetryContext
{
    Node                    *mClientNode = nullptr;
    MockTcpDnsServer        *mDnsServer  = nullptr;
    Dns::Client::QueryConfig mConfig     = {};
    AddressResult            mRetryResult;
    uint32_t                 mFirstCallCount = 0;
    Error                    mFirstError     = kErrorNone;

    static void HandleFirst(otError aError, const otDnsAddressResponse *, void *aContext)
    {
        ReentrantRetryContext &self = *static_cast<ReentrantRetryContext *>(aContext);

        self.mFirstCallCount++;
        self.mFirstError       = aError;
        self.mDnsServer->mMode = MockTcpDnsServer::kModeNormal;

        SuccessOrQuit(self.mClientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse,
                                                                          &self.mRetryResult, &self.mConfig));
    }
};

struct ReentrantStopContext
{
    Node    *mClientNode = nullptr;
    uint32_t mCallCount  = 0;
    Error    mError      = kErrorNone;

    static void HandleFirst(otError aError, const otDnsAddressResponse *, void *aContext)
    {
        ReentrantStopContext &self = *static_cast<ReentrantStopContext *>(aContext);

        self.mCallCount++;
        self.mError = aError;
        self.mClientNode->Get<Dns::Client>().Stop();
    }
};

struct DummyAcceptServer
{
    TcpServer                   *mServer = nullptr;
    std::vector<TcpConnection *> mConns;

    static TcpAcceptAction HandleAccept(TcpServer *, TcpConnection *aConn, const Ip6::SockAddr *, void *aContext)
    {
        static_cast<DummyAcceptServer *>(aContext)->mConns.push_back(aConn);
        return TcpService::kAcceptActionAccept;
    }

    void Start(Node &aNode, const Ip6::Address &aAddr, uint16_t aPort)
    {
        TcpServerConfig config;

        config.Clear();
        config.GetLocalAddr().SetAddress(aAddr);
        config.GetLocalAddr().SetPort(aPort);
        config.mAcceptCallback = HandleAccept;
        config.mContext        = this;
        SuccessOrQuit(aNode.Get<TcpService>().Listen(config, mServer));
    }

    void Stop(void)
    {
        for (TcpConnection *conn : mConns)
        {
            conn->Abort();
        }

        mConns.clear();

        if (mServer != nullptr)
        {
            mServer->Stop();
            mServer = nullptr;
        }
    }
};

void TestReservedInternalSlotAndReentrancy(void)
{
    Core              nexus;
    Node             *serverNode;
    Node             *clientNode;
    MockTcpDnsServer  dnsServer;
    DummyAcceptServer dummyServer;
    Ip6::Address      serverAddr;
    uint16_t          serverInitBufs;
    uint16_t          clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestReservedInternalSlotAndReentrancy");

    SetupTwoNodeNetwork(nexus, serverNode, clientNode);

    serverAddr     = serverNode->Get<Mle::Mle>().GetMeshLocalEid();
    serverInitBufs = GetAllocatedBufferCount(*serverNode);
    clientInitBufs = GetAllocatedBufferCount(*clientNode);

    dnsServer.Start(*serverNode, serverAddr, kDnsPortA, /* aInternal */ true);
    dummyServer.Start(*serverNode, serverAddr, kExternalDummyPort);

    {
        std::vector<TcpConnection *> extConns;
        TcpConnectConfig             extConfig;
        TcpConnection               *overflowConn = nullptr;
        Dns::Client::QueryConfig     dnsConfig    = MakeTcpQueryConfig(serverAddr);
        AddressResult                result;

        extConfig.Clear();
        extConfig.GetPeerAddr().SetAddress(serverAddr);
        extConfig.GetPeerAddr().SetPort(kExternalDummyPort);

        for (uint16_t i = 0; i < TcpService::kMaxExternalConnections; i++)
        {
            TcpConnection *conn = nullptr;

            SuccessOrQuit(clientNode->Get<TcpService>().Connect(extConfig, conn));
            extConns.push_back(conn);
        }

        VerifyOrQuit(clientNode->Get<TcpService>().Connect(extConfig, overflowConn) == kErrorNoBufs);
        VerifyOrQuit(overflowConn == nullptr);

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result,
                                                                    &dnsConfig));
        nexus.AdvanceTime(1000);

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorNone);

        for (TcpConnection *conn : extConns)
        {
            conn->Abort();
        }
    }

    dummyServer.Stop();
    dnsServer.CloseActiveConn(/* aAbort */ false);
    nexus.AdvanceTime(500);
    VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);

    dnsServer.mMode = MockTcpDnsServer::kModeAbortOnQuery;
    {
        ReentrantRetryContext retryCtx;

        retryCtx.mClientNode = clientNode;
        retryCtx.mDnsServer  = &dnsServer;
        retryCtx.mConfig     = MakeTcpQueryConfig(serverAddr);

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kHostName, ReentrantRetryContext::HandleFirst,
                                                                    &retryCtx, &retryCtx.mConfig));
        nexus.AdvanceTime(1500);

        VerifyOrQuit(retryCtx.mFirstCallCount == 1);
        VerifyOrQuit(retryCtx.mFirstError == kErrorAbort);
        VerifyOrQuit(retryCtx.mRetryResult.mCallCount == 1);
        VerifyOrQuit(retryCtx.mRetryResult.mError == kErrorNone);
    }

    dnsServer.mMode = MockTcpDnsServer::kModeHoldResponses;
    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        ReentrantStopContext     stopCtx;
        AddressResult            secondResult;

        stopCtx.mClientNode = clientNode;

        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kHostName, ReentrantStopContext::HandleFirst,
                                                                    &stopCtx, &config));
        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse,
                                                                    &secondResult, &config));
        nexus.AdvanceTime(500);
        VerifyOrQuit(dnsServer.mHeldResponses.size() == 2);

        dnsServer.FlushHeldCoalesced();
        nexus.AdvanceTime(500);

        VerifyOrQuit(stopCtx.mCallCount == 1);
        VerifyOrQuit(stopCtx.mError == kErrorNone);
        VerifyOrQuit(secondResult.mCallCount == 1);
        VerifyOrQuit(secondResult.mError == kErrorAbort);
        VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);

        SuccessOrQuit(clientNode->Get<Dns::Client>().Start());
        dnsServer.mMode = MockTcpDnsServer::kModeNormal;
        secondResult.Reset();
        SuccessOrQuit(clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse,
                                                                    &secondResult, &config));
        nexus.AdvanceTime(1000);
        VerifyOrQuit(secondResult.mCallCount == 1);
        VerifyOrQuit(secondResult.mError == kErrorNone);
    }

    nexus.AdvanceTime(12 * 1000);
    dnsServer.Stop();
    nexus.AdvanceTime(500);

    VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(serverNode->Get<TcpService>().GetActiveConnectionCount() == 0);
    VerifyOrQuit(GetAllocatedBufferCount(*clientNode) == clientInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(*serverNode) == serverInitBufs);
}

void TestTimeoutAndStopCleanup(void)
{
    Core             nexus;
    Node            *serverNode;
    Node            *clientNode;
    MockTcpDnsServer dnsServer;
    Ip6::Address     serverAddr;
    uint16_t         serverInitBufs;
    uint16_t         clientInitBufs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTimeoutAndStopCleanup");

    SetupTwoNodeNetwork(nexus, serverNode, clientNode);

    serverAddr     = serverNode->Get<Mle::Mle>().GetMeshLocalEid();
    serverInitBufs = GetAllocatedBufferCount(*serverNode);
    clientInitBufs = GetAllocatedBufferCount(*clientNode);

    dnsServer.Start(*serverNode, serverAddr, kDnsPortA);

    dnsServer.mMode = MockTcpDnsServer::kModeBlackhole;
    {
        Dns::Client::QueryConfig config =
            MakeTcpQueryConfig(serverAddr, kDnsPortA, /* aTimeout */ 1000, /* aMaxTx */ 2);
        AddressResult result;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(2500);

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorResponseTimeout);
        VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);
        VerifyOrQuit(serverNode->Get<TcpService>().GetActiveConnectionCount() == 0);
        VerifyOrQuit(GetAllocatedBufferCount(*clientNode) == clientInitBufs);
        VerifyOrQuit(GetAllocatedBufferCount(*serverNode) == serverInitBufs);
    }

    dnsServer.mMode             = MockTcpDnsServer::kModeSendPartialOnly;
    dnsServer.mPartialSendBytes = 20;
    {
        Dns::Client::QueryConfig config =
            MakeTcpQueryConfig(serverAddr, kDnsPortA, /* aTimeout */ 5000, /* aMaxTx */ 1);
        AddressResult result;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        nexus.AdvanceTime(500);

        VerifyOrQuit(result.mCallCount == 0);
        VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 1);

        clientNode->Get<Dns::Client>().Stop();
        nexus.AdvanceTime(500);

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorAbort);
        VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);
        VerifyOrQuit(serverNode->Get<TcpService>().GetActiveConnectionCount() == 0);
        VerifyOrQuit(GetAllocatedBufferCount(*clientNode) == clientInitBufs);
        VerifyOrQuit(GetAllocatedBufferCount(*serverNode) == serverInitBufs);
    }

    SuccessOrQuit(clientNode->Get<Dns::Client>().Start());
    dnsServer.mMode = MockTcpDnsServer::kModeNormal;
    {
        Dns::Client::QueryConfig config = MakeTcpQueryConfig(serverAddr);
        AddressResult            result;

        SuccessOrQuit(
            clientNode->Get<Dns::Client>().ResolveAddress(kHostName, AddressResult::HandleResponse, &result, &config));
        clientNode->Get<Dns::Client>().Stop();
        nexus.AdvanceTime(500);

        VerifyOrQuit(result.mCallCount == 1);
        VerifyOrQuit(result.mError == kErrorAbort);
        VerifyOrQuit(clientNode->Get<TcpService>().GetActiveConnectionCount() == 0);
        VerifyOrQuit(serverNode->Get<TcpService>().GetActiveConnectionCount() == 0);
        VerifyOrQuit(GetAllocatedBufferCount(*clientNode) == clientInitBufs);
        VerifyOrQuit(GetAllocatedBufferCount(*serverNode) == serverInitBufs);
    }

    dnsServer.Stop();
    nexus.AdvanceTime(500);
    VerifyOrQuit(GetAllocatedBufferCount(*clientNode) == clientInitBufs);
    VerifyOrQuit(GetAllocatedBufferCount(*serverNode) == serverInitBufs);
}

#endif // OPENTHREAD_CONFIG_DNS_CLIENT_ENABLE && OPENTHREAD_CONFIG_DNS_CLIENT_OVER_TCP_ENABLE &&
       // OPENTHREAD_CONFIG_DNS_CLIENT_SERVICE_DISCOVERY_ENABLE &&
       // OPENTHREAD_CONFIG_DNS_CLIENT_ARBITRARY_RECORD_QUERY_ENABLE && OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE &&
       // (OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0) && (OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS > 0)

} // namespace Nexus
} // namespace ot

int main(void)
{
#if OPENTHREAD_CONFIG_DNS_CLIENT_ENABLE && OPENTHREAD_CONFIG_DNS_CLIENT_OVER_TCP_ENABLE &&                 \
    OPENTHREAD_CONFIG_DNS_CLIENT_SERVICE_DISCOVERY_ENABLE &&                                               \
    OPENTHREAD_CONFIG_DNS_CLIENT_ARBITRARY_RECORD_QUERY_ENABLE && OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE && \
    (OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0) && (OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS > 0)
    ot::Nexus::TestBasicAaaaSrvTxtQueries();
    ot::Nexus::TestLargeResponseAndChunkedDelivery();
    ot::Nexus::TestSequentialReusePipeliningAndIdleTimeout();
    ot::Nexus::TestServerSwitching();
    ot::Nexus::TestPeerCloseResetRefusedMalformedAndReconnect();
    ot::Nexus::TestReservedInternalSlotAndReentrancy();
    ot::Nexus::TestTimeoutAndStopCleanup();
#endif
    printf("All tests passed\n");
    return 0;
}
