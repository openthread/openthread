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

#include <openthread/sntp.h>

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormNetworkTime = 13 * 1000;
static constexpr uint32_t kAttachTime      = 10 * 1000;
static constexpr uint32_t kDeliveryTime    = 100;
static constexpr uint32_t kRetxTime        = OPENTHREAD_CONFIG_SNTP_CLIENT_RESPONSE_TIMEOUT;

static constexpr uint16_t kNtpPort     = 123;
static constexpr uint32_t kTimeAt1970  = 2208988800UL;
static constexpr uint32_t kTrustedTime = 1700000000;
static constexpr uint32_t kForgedTime  = 1;

static constexpr uint8_t kMaxQueries = 8;

OT_TOOL_PACKED_BEGIN
struct NtpTimestamp : public Equatable<NtpTimestamp>
{
    uint32_t mSeconds;  // Big-endian
    uint32_t mFraction; // Big-endian
} OT_TOOL_PACKED_END;

OT_TOOL_PACKED_BEGIN
struct NtpMessage : public Clearable<NtpMessage>
{
    static constexpr uint8_t kFlagsServer = (4 << 3) | 4; // Version 4, mode 4 (server)

    uint8_t      mFlags;
    uint8_t      mStratum;
    uint8_t      mPoll;
    uint8_t      mPrecision;
    uint32_t     mRootDelay;
    uint32_t     mRootDispersion;
    uint32_t     mReferenceId;
    NtpTimestamp mReferenceTimestamp;
    NtpTimestamp mOriginateTimestamp;
    NtpTimestamp mRxTimestamp;
    NtpTimestamp mTxTimestamp;
} OT_TOOL_PACKED_END;

static_assert(sizeof(NtpMessage) == 48, "NtpMessage is not packed");

struct Server
{
    // A UDP socket on a node. It records the queries it receives and
    // sends only the replies that the test asks for.

    Server(Node &aNode, uint16_t aPort)
        : mSocket(aNode.GetInstance(), HandleUdp, this)
        , mNumQueries(0)
        , mClientPort(0)
    {
        mLocalAddr.Clear();
        SuccessOrQuit(mSocket.Open(Ip6::kNetifThreadInternal));
        SuccessOrQuit(mSocket.Bind(aPort));
    }

    ~Server(void) { SuccessOrQuit(mSocket.Close()); }

    static void HandleUdp(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
    {
        Server                 &self        = *static_cast<Server *>(aContext);
        const Message          &message     = AsCoreType(aMessage);
        const Ip6::MessageInfo &messageInfo = AsCoreType(aMessageInfo);
        NtpMessage              query;

        SuccessOrQuit(message.Read(message.GetOffset(), query));
        VerifyOrQuit(self.mNumQueries < kMaxQueries);

        self.mTimestamps[self.mNumQueries++] = query.mTxTimestamp;
        self.mLocalAddr                      = messageInfo.GetSockAddr();
        self.mClientAddr                     = messageInfo.GetPeerAddr();
        self.mClientPort                     = messageInfo.GetPeerPort();
    }

    Ip6::Udp::Socket mSocket;
    uint8_t          mNumQueries;
    NtpTimestamp     mTimestamps[kMaxQueries];
    Ip6::Address     mLocalAddr; // Address on which the last query was received
    Ip6::Address     mClientAddr;
    uint16_t         mClientPort;
};

struct Result
{
    static void Handle(void *aContext, uint64_t aTime, otError aResult)
    {
        Result &self = *static_cast<Result *>(aContext);

        self.mCount++;
        self.mTime  = aTime;
        self.mError = aResult;
    }

    uint32_t mCount = 0;
    uint64_t mTime  = 0;
    otError  mError = OT_ERROR_NONE;
};

static void SendQuery(Node               &aClient,
                      const Ip6::Address &aServerAddr,
                      Result             &aResult,
                      const Ip6::Address *aSourceAddr = nullptr)
{
    Ip6::MessageInfo info;
    otSntpQuery      query;

    info.SetPeerAddr(aServerAddr);
    info.SetPeerPort(kNtpPort);

    if (aSourceAddr != nullptr)
    {
        info.SetSockAddr(*aSourceAddr);
    }

    query.mMessageInfo = &info;
    SuccessOrQuit(otSntpClientQuery(&aClient.GetInstance(), &query, Result::Handle, &aResult));
}

static void SendReply(Server             &aServer,
                      const Ip6::Address &aClientAddr,
                      uint16_t            aClientPort,
                      const NtpTimestamp &aOriginateTimestamp,
                      uint32_t            aUnixTime)
{
    NtpMessage        reply;
    OwnedPtr<Message> message;
    Ip6::MessageInfo  info;

    reply.Clear();
    reply.mFlags                = NtpMessage::kFlagsServer;
    reply.mStratum              = 1;
    reply.mOriginateTimestamp   = aOriginateTimestamp;
    reply.mTxTimestamp.mSeconds = BigEndian::HostSwap32(aUnixTime + kTimeAt1970);

    SuccessOrQuit(aServer.mSocket.NewMessage(message));
    SuccessOrQuit(message->Append(reply));
    info.SetSockAddr(aServer.mLocalAddr);
    info.SetPeerAddr(aClientAddr);
    info.SetPeerPort(aClientPort);
    SuccessOrQuit(aServer.mSocket.SendTo(message.PassOwnership(), info));

    Core::Get().AdvanceTime(kDeliveryTime);
}

static void FormNetwork(Core &aNexus, Node &aClient, Node &aTrusted, Node &aOther)
{
    aNexus.AdvanceTime(0);

    aClient.Form();
    aNexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(aClient.Get<Mle::Mle>().IsLeader());

    aTrusted.Join(aClient, Node::kAsFed);
    aOther.Join(aClient, Node::kAsFed);
    aNexus.AdvanceTime(kAttachTime);
    VerifyOrQuit(aTrusted.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(aOther.Get<Mle::Mle>().IsChild());
}

void TestSntpClientResponseValidation(void)
{
    // Validates that a response is accepted only from the address and
    // port to which the query was sent, and only if it echoes the full
    // transmit timestamp of the query.

    Core         nexus;
    Node        &client  = nexus.CreateNode();
    Node        &trusted = nexus.CreateNode();
    Node        &other   = nexus.CreateNode();
    Result       result;
    NtpTimestamp timestamp;
    NtpTimestamp badTimestamp;

    Log("TestSntpClientResponseValidation");

    FormNetwork(nexus, client, trusted, other);

    {
        Server server(trusted, kNtpPort);
        Server wrongPortServer(trusted, kNtpPort + 1);
        Server otherServer(other, kNtpPort);

        SendQuery(client, trusted.Get<Mle::Mle>().GetMeshLocalEid(), result);
        nexus.AdvanceTime(kDeliveryTime);
        VerifyOrQuit(server.mNumQueries == 1);
        VerifyOrQuit(otherServer.mNumQueries == 0);
        timestamp = server.mTimestamps[0];

        Log("Reply from a node that was not queried");
        SendReply(otherServer, server.mClientAddr, server.mClientPort, timestamp, kForgedTime);
        VerifyOrQuit(result.mCount == 0);

        Log("Reply from a wrong port of the queried node");
        wrongPortServer.mLocalAddr = server.mLocalAddr;
        SendReply(wrongPortServer, server.mClientAddr, server.mClientPort, timestamp, kForgedTime);
        VerifyOrQuit(result.mCount == 0);

        Log("Reply with a wrong seconds field in the originate timestamp");
        badTimestamp = timestamp;
        badTimestamp.mSeconds ^= BigEndian::HostSwap32(1);
        SendReply(server, server.mClientAddr, server.mClientPort, badTimestamp, kForgedTime);
        VerifyOrQuit(result.mCount == 0);

        Log("Reply with a wrong fraction field in the originate timestamp");
        badTimestamp = timestamp;
        badTimestamp.mFraction ^= BigEndian::HostSwap32(1);
        SendReply(server, server.mClientAddr, server.mClientPort, badTimestamp, kForgedTime);
        VerifyOrQuit(result.mCount == 0);

        Log("Valid reply");
        SendReply(server, server.mClientAddr, server.mClientPort, timestamp, kTrustedTime);
        VerifyOrQuit(result.mCount == 1);
        VerifyOrQuit(result.mError == OT_ERROR_NONE);
        VerifyOrQuit(result.mTime == kTrustedTime);

        Log("Second copy of the valid reply");
        SendReply(server, server.mClientAddr, server.mClientPort, timestamp, kForgedTime);
        VerifyOrQuit(result.mCount == 1);
    }
}

void TestSntpClientSourceAddress(void)
{
    // Validates that a response is accepted only on the address from
    // which the query was sent, when the caller specifies it.

    Core         nexus;
    Node        &client  = nexus.CreateNode();
    Node        &trusted = nexus.CreateNode();
    Node        &other   = nexus.CreateNode();
    Result       result;
    Ip6::Address rloc;

    Log("TestSntpClientSourceAddress");

    FormNetwork(nexus, client, trusted, other);

    {
        Server server(trusted, kNtpPort);

        rloc = client.Get<Mle::Mle>().GetMeshLocalRloc();

        SendQuery(client, trusted.Get<Mle::Mle>().GetMeshLocalEid(), result, &rloc);
        nexus.AdvanceTime(kDeliveryTime);
        VerifyOrQuit(server.mNumQueries == 1);
        VerifyOrQuit(server.mClientAddr == rloc);

        Log("Reply to another address of the client");
        SendReply(server, client.Get<Mle::Mle>().GetMeshLocalEid(), server.mClientPort, server.mTimestamps[0],
                  kForgedTime);
        VerifyOrQuit(result.mCount == 0);

        Log("Reply to the address from which the query was sent");
        SendReply(server, rloc, server.mClientPort, server.mTimestamps[0], kTrustedTime);
        VerifyOrQuit(result.mCount == 1);
        VerifyOrQuit(result.mError == OT_ERROR_NONE);
        VerifyOrQuit(result.mTime == kTrustedTime);
    }
}

void TestSntpClientRandomTimestamps(void)
{
    // Validates that pending queries use different and non-zero
    // transmit timestamps, where both the seconds and the fraction
    // change, and that each response is matched to its own query.

    Core   nexus;
    Node  &client  = nexus.CreateNode();
    Node  &trusted = nexus.CreateNode();
    Node  &other   = nexus.CreateNode();
    Result results[kMaxQueries];

    Log("TestSntpClientRandomTimestamps");

    FormNetwork(nexus, client, trusted, other);

    {
        Server server(trusted, kNtpPort);

        for (Result &result : results)
        {
            uint8_t numQueries = server.mNumQueries;

            // Queries are delivered one at a time so that the order in
            // which the server records them is known.

            SendQuery(client, trusted.Get<Mle::Mle>().GetMeshLocalEid(), result);
            nexus.AdvanceTime(kDeliveryTime);
            VerifyOrQuit(server.mNumQueries == numQueries + 1);
        }

        for (uint8_t i = 0; i < kMaxQueries; i++)
        {
            VerifyOrQuit(server.mTimestamps[i].mSeconds != 0 || server.mTimestamps[i].mFraction != 0);

            for (uint8_t j = 0; j < i; j++)
            {
                VerifyOrQuit(server.mTimestamps[i].mSeconds != server.mTimestamps[j].mSeconds);
                VerifyOrQuit(server.mTimestamps[i].mFraction != server.mTimestamps[j].mFraction);
            }
        }

        // Reply in reverse order.

        for (uint8_t i = kMaxQueries; i > 0; i--)
        {
            SendReply(server, server.mClientAddr, server.mClientPort, server.mTimestamps[i - 1], kTrustedTime + i - 1);
        }

        for (uint8_t i = 0; i < kMaxQueries; i++)
        {
            VerifyOrQuit(results[i].mCount == 1);
            VerifyOrQuit(results[i].mError == OT_ERROR_NONE);
            VerifyOrQuit(results[i].mTime == kTrustedTime + i);
        }
    }
}

void TestSntpClientRetransmission(void)
{
    // Validates that a query still completes when the source address
    // of its first transmission is removed before the retransmission.

    Core                       nexus;
    Node                      &client  = nexus.CreateNode();
    Node                      &trusted = nexus.CreateNode();
    Node                      &other   = nexus.CreateNode();
    Result                     result;
    Ip6::Netif::UnicastAddress tempAddr;

    Log("TestSntpClientRetransmission");

    FormNetwork(nexus, client, trusted, other);

    {
        Server server(trusted, kNtpPort);

        // The added address differs from the server address only in its
        // last byte, so it is selected as the longest prefix match.

        tempAddr.InitAsThreadOriginMeshLocal();
        tempAddr.mPrefixLength = 128;
        tempAddr.GetAddress()  = trusted.Get<Mle::Mle>().GetMeshLocalEid();
        tempAddr.GetAddress().mFields.m8[15] ^= 1;
        client.Get<ThreadNetif>().AddUnicastAddress(tempAddr);

        SendQuery(client, trusted.Get<Mle::Mle>().GetMeshLocalEid(), result);
        nexus.AdvanceTime(kDeliveryTime);
        VerifyOrQuit(server.mNumQueries == 1);
        VerifyOrQuit(server.mClientAddr == tempAddr.GetAddress());

        client.Get<ThreadNetif>().RemoveUnicastAddress(tempAddr);

        nexus.AdvanceTime(kRetxTime);
        VerifyOrQuit(server.mNumQueries == 2);
        VerifyOrQuit(server.mTimestamps[1] == server.mTimestamps[0]);
        VerifyOrQuit(server.mClientAddr == client.Get<Mle::Mle>().GetMeshLocalEid());
        VerifyOrQuit(result.mCount == 0);

        SendReply(server, server.mClientAddr, server.mClientPort, server.mTimestamps[1], kTrustedTime);
        VerifyOrQuit(result.mCount == 1);
        VerifyOrQuit(result.mError == OT_ERROR_NONE);
        VerifyOrQuit(result.mTime == kTrustedTime);
    }
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestSntpClientResponseValidation();
    ot::Nexus::TestSntpClientSourceAddress();
    ot::Nexus::TestSntpClientRandomTimestamps();
    ot::Nexus::TestSntpClientRetransmission();
    printf("All tests passed\n");
    return 0;
}
