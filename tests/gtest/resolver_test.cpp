/*
 *  Copyright (c) 2027, The OpenThread Authors.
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

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>

#include <openthread/nat64.h>
#include <openthread/openthread-system.h>
#include <openthread/platform/dns.h>
#include <openthread/platform/toolchain.h>

#include "posix/platform/platform-posix.h"
#include "posix/platform/resolver.hpp"

using namespace ot::Posix;

// `resolver.cpp` takes these from the rest of the POSIX platform, and the last one from a core that is built with
// upstream DNS. The checks under test use none of them.
otInstance *gInstance = nullptr;

uint32_t otSysGetInfraNetifIndex(void) { return 0; }

const char *otSysGetInfraNetifName(void) { return nullptr; }

OT_TOOL_WEAK void otPlatDnsUpstreamQueryDone(otInstance *, otPlatDnsUpstreamQuery *, otMessage *) {}

namespace {

constexpr uint16_t kDnsPort   = 53;
constexpr uint16_t kMessageId = 0x1a2b;

constexpr uint32_t kInfraNetifIndex = 3;
constexpr uint32_t kOtherNetifIndex = 4;

constexpr char kServer4[]          = "192.0.2.53";
constexpr char kServer6[]          = "2001:db8::53";
constexpr char kLinkLocalServer6[] = "fe80::53";

// A query that was sent to an IPv4 server, an IPv6 server and a link-local IPv6 server.
Resolver::QueryInfo MakeQueryInfo(void)
{
    Resolver::QueryInfo queryInfo;
    otIp4Address        server4;

    memset(&queryInfo, 0, sizeof(queryInfo));
    queryInfo.mInfraNetifIndex = kInfraNetifIndex;
    queryInfo.mMessageId       = kMessageId;

    EXPECT_EQ(inet_pton(AF_INET, kServer4, &server4), 1);
    otIp4ToIp4MappedIp6Address(&server4, &queryInfo.mServers[0]);
    EXPECT_EQ(inet_pton(AF_INET6, kServer6, &queryInfo.mServers[1]), 1);
    EXPECT_EQ(inet_pton(AF_INET6, kLinkLocalServer6, &queryInfo.mServers[2]), 1);
    queryInfo.mServerCount = 3;

    return queryInfo;
}

sockaddr_storage MakeSender4(const char *aAddress, uint16_t aPort)
{
    sockaddr_storage sender;
    sockaddr_in      sender4;

    memset(&sender, 0, sizeof(sender));
    memset(&sender4, 0, sizeof(sender4));
    sender4.sin_family = AF_INET;
    sender4.sin_port   = htons(aPort);
    EXPECT_EQ(inet_pton(AF_INET, aAddress, &sender4.sin_addr), 1);
    memcpy(&sender, &sender4, sizeof(sender4));

    return sender;
}

sockaddr_storage MakeSender6(const char *aAddress, uint16_t aPort, uint32_t aScopeId = 0)
{
    sockaddr_storage sender;
    sockaddr_in6     sender6;

    memset(&sender, 0, sizeof(sender));
    memset(&sender6, 0, sizeof(sender6));
    sender6.sin6_family   = AF_INET6;
    sender6.sin6_port     = htons(aPort);
    sender6.sin6_scope_id = aScopeId;
    EXPECT_EQ(inet_pton(AF_INET6, aAddress, &sender6.sin6_addr), 1);
    memcpy(&sender, &sender6, sizeof(sender6));

    return sender;
}

// A DNS header followed by a few bytes that stand for the rest of the message.
struct Datagram
{
    static constexpr uint16_t kHeaderSize = 12;
    static constexpr uint16_t kSize       = kHeaderSize + 20;

    Datagram(uint16_t aMessageId, bool aIsResponse)
    {
        memset(mBytes, 0, sizeof(mBytes));
        mBytes[0] = static_cast<uint8_t>(aMessageId >> 8);
        mBytes[1] = static_cast<uint8_t>(aMessageId);
        mBytes[2] = aIsResponse ? 0x81 : 0x01; // QR and RD
        mBytes[3] = aIsResponse ? 0x80 : 0x00; // RA
    }

    uint8_t mBytes[kSize];
};

Resolver::ResponseAction Check(const sockaddr_storage &aSender,
                               const Datagram         &aDatagram,
                               uint16_t                aLength = Datagram::kSize)
{
    return Resolver::CheckResponse(MakeQueryInfo(), aSender, aDatagram.mBytes, aLength);
}

TEST(ResolverCheckResponse, ForwardsResponseFromQueriedServers)
{
    const Datagram response(kMessageId, /* aIsResponse */ true);

    EXPECT_EQ(Check(MakeSender4(kServer4, kDnsPort), response), Resolver::kForwardResponse);
    EXPECT_EQ(Check(MakeSender6(kServer6, kDnsPort), response), Resolver::kForwardResponse);
    EXPECT_EQ(Check(MakeSender6(kLinkLocalServer6, kDnsPort, kInfraNetifIndex), response), Resolver::kForwardResponse);

    // The interface only matters for a link-local server.
    EXPECT_EQ(Check(MakeSender6(kServer6, kDnsPort, kOtherNetifIndex), response), Resolver::kForwardResponse);

    // A response may be no more than a header.
    EXPECT_EQ(Check(MakeSender4(kServer4, kDnsPort), response, Datagram::kHeaderSize), Resolver::kForwardResponse);
}

TEST(ResolverCheckResponse, IgnoresOtherSenders)
{
    const Datagram      response(kMessageId, /* aIsResponse */ true);
    Resolver::QueryInfo noServers = MakeQueryInfo();
    sockaddr_storage    unknownFamily;

    // The datagram itself would be forwarded if it came from a server the query was sent to.
    EXPECT_EQ(Check(MakeSender4("192.0.2.54", kDnsPort), response), Resolver::kIgnoreResponse);
    EXPECT_EQ(Check(MakeSender6("2001:db8::54", kDnsPort), response), Resolver::kIgnoreResponse);

    // An IPv4 server is not queried over an IPv6 socket, which would report its address like this.
    EXPECT_EQ(Check(MakeSender6("::ffff:192.0.2.53", kDnsPort), response), Resolver::kIgnoreResponse);

    // The address of a link-local server, but not on the infra interface.
    EXPECT_EQ(Check(MakeSender6(kLinkLocalServer6, kDnsPort, kOtherNetifIndex), response), Resolver::kIgnoreResponse);
    EXPECT_EQ(Check(MakeSender6(kLinkLocalServer6, kDnsPort, /* aScopeId */ 0), response), Resolver::kIgnoreResponse);

    // The address of a server, but not its DNS port.
    EXPECT_EQ(Check(MakeSender4(kServer4, 5353), response), Resolver::kIgnoreResponse);
    EXPECT_EQ(Check(MakeSender6(kServer6, 0), response), Resolver::kIgnoreResponse);

    memset(&unknownFamily, 0, sizeof(unknownFamily));
    EXPECT_EQ(Check(unknownFamily, response), Resolver::kIgnoreResponse);

    // A query that reached no server has nobody to hear from.
    noServers.mServerCount = 0;
    EXPECT_EQ(Resolver::CheckResponse(noServers, MakeSender4(kServer4, kDnsPort), response.mBytes, Datagram::kSize),
              Resolver::kIgnoreResponse);

    // Junk and empty datagrams from elsewhere do not end the transaction.
    EXPECT_EQ(Check(MakeSender4("192.0.2.54", 40000), response, 1), Resolver::kIgnoreResponse);
    EXPECT_EQ(Resolver::CheckResponse(MakeQueryInfo(), MakeSender6("2001:db8::54", 40000), nullptr, 0),
              Resolver::kIgnoreResponse);
}

TEST(ResolverCheckResponse, RejectsWhatDoesNotAnswerTheQuery)
{
    const sockaddr_storage server = MakeSender6(kServer6, kDnsPort);
    const Datagram         response(kMessageId, /* aIsResponse */ true);

    // Shorter than a DNS header.
    EXPECT_EQ(Resolver::CheckResponse(MakeQueryInfo(), server, nullptr, 0), Resolver::kRejectResponse);
    EXPECT_EQ(Check(server, response, Datagram::kHeaderSize - 1), Resolver::kRejectResponse);

    // Another message ID.
    EXPECT_EQ(Check(server, Datagram(0x1a2c, /* aIsResponse */ true)), Resolver::kRejectResponse);
    EXPECT_EQ(Check(server, Datagram(0x2b1a, /* aIsResponse */ true)), Resolver::kRejectResponse);

    // The query itself, sent back.
    EXPECT_EQ(Check(server, Datagram(kMessageId, /* aIsResponse */ false)), Resolver::kRejectResponse);
}

} // namespace
