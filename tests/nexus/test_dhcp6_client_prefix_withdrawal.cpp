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

#include "net/dhcp6_types.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormNetworkTime   = 13 * 1000;
static constexpr uint32_t kAttachTime        = 200 * 1000;
static constexpr uint32_t kNetDataUpdateTime = 10 * 1000;
static constexpr uint32_t kAssignTime        = 300 * 1000;

static constexpr char kPrefixA[] = "2001:db8:a::/64";
static constexpr char kPrefixB[] = "2001:db8:b::/64";

struct ServerFilter
{
    bool     mDropSolicits;
    uint16_t mNumDropped;
};

static bool HandleServerUdp(void *aContext, const otMessage *aMessage, const otMessageInfo *aMessageInfo)
{
    // Returning `true` marks the message as handled, so the DHCPv6
    // server on the node does not receive it.

    OT_UNUSED_VARIABLE(aMessage);

    ServerFilter &filter = *static_cast<ServerFilter *>(aContext);
    bool          drop;

    drop = filter.mDropSolicits && (aMessageInfo->mSockPort == Dhcp6::kDhcpServerPort);

    if (drop)
    {
        filter.mNumDropped++;
    }

    return drop;
}

static void AddDhcpPrefix(Node &aNode, const char *aPrefix)
{
    NetworkData::OnMeshPrefixConfig config;

    config.Clear();
    SuccessOrQuit(config.GetPrefix().FromString(aPrefix));
    config.mOnMesh     = true;
    config.mStable     = true;
    config.mDhcp       = true;
    config.mPreference = NetworkData::kRoutePreferenceMedium;

    SuccessOrQuit(aNode.Get<NetworkData::Local>().AddOnMeshPrefix(config));
    aNode.Get<NetworkData::Notifier>().HandleServerDataUpdated();
}

static void RemoveDhcpPrefix(Node &aNode, const char *aPrefix)
{
    Ip6::Prefix prefix;

    SuccessOrQuit(prefix.FromString(aPrefix));
    SuccessOrQuit(aNode.Get<NetworkData::Local>().RemoveOnMeshPrefix(prefix));
    aNode.Get<NetworkData::Notifier>().HandleServerDataUpdated();
}

static bool HasDhcpAddress(Node &aNode, const char *aPrefix)
{
    bool        found = false;
    Ip6::Prefix prefix;

    SuccessOrQuit(prefix.FromString(aPrefix));

    for (const Ip6::Netif::UnicastAddress &addr : aNode.Get<ThreadNetif>().GetUnicastAddresses())
    {
        if ((addr.mAddressOrigin == Ip6::Netif::kOriginDhcp6) && addr.GetAddress().MatchesPrefix(prefix))
        {
            found = true;
            break;
        }
    }

    return found;
}

enum NextPrefixMode : uint8_t
{
    kSamePrefix,           // The withdrawn prefix is added again.
    kNewPrefix,            // A new prefix is added after the first one is withdrawn.
    kNewPrefixOtherServer, // A new prefix from another server is added before the first one is withdrawn.
};

void TestDhcp6ClientPrefixWithdrawal(NextPrefixMode aMode)
{
    // Validate that the DHCPv6 client can get an address after a
    // prefix is withdrawn from the Network Data while the client is
    // still soliciting an address for it.

    Core          nexus;
    Node         &server1    = nexus.CreateNode();
    Node         &server2    = nexus.CreateNode();
    Node         &client     = nexus.CreateNode();
    Node         &nextServer = (aMode == kNewPrefixOtherServer) ? server2 : server1;
    const char   *nextPrefix = (aMode == kSamePrefix) ? kPrefixA : kPrefixB;
    ServerFilter  filter     = {true, 0};
    otUdpReceiver receiver;

    Log("---------------------------------------------------------------------------------------");
    Log("TestDhcp6ClientPrefixWithdrawal(mode:%u)", aMode);

    nexus.AdvanceTime(0);

    server1.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(server1.Get<Mle::Mle>().IsLeader());

    server2.Join(server1);
    client.Join(server1);
    nexus.AdvanceTime(kAttachTime);
    VerifyOrQuit(server2.Get<Mle::Mle>().IsRouter());
    VerifyOrQuit(client.Get<Mle::Mle>().IsAttached());

    receiver.mNext    = nullptr;
    receiver.mHandler = HandleServerUdp;
    receiver.mContext = &filter;
    SuccessOrQuit(otUdpAddReceiver(&server1.GetInstance(), &receiver));

    Log("Add the first prefix, its server does not answer");
    AddDhcpPrefix(server1, kPrefixA);
    nexus.AdvanceTime(kNetDataUpdateTime);
    VerifyOrQuit(filter.mNumDropped > 0);
    VerifyOrQuit(!HasDhcpAddress(client, kPrefixA));

    if (aMode == kNewPrefixOtherServer)
    {
        AddDhcpPrefix(nextServer, nextPrefix);
        nexus.AdvanceTime(kNetDataUpdateTime);
    }

    Log("Withdraw the first prefix while the client is soliciting");
    RemoveDhcpPrefix(server1, kPrefixA);
    nexus.AdvanceTime(kNetDataUpdateTime);

    if (aMode != kNewPrefixOtherServer)
    {
        filter.mDropSolicits = false;
        AddDhcpPrefix(nextServer, nextPrefix);
    }

    Log("Check that the client gets an address for the next prefix");
    nexus.AdvanceTime(kAssignTime);
    VerifyOrQuit(HasDhcpAddress(client, nextPrefix));

    Log("Withdraw the next prefix and check that the address is removed");
    RemoveDhcpPrefix(nextServer, nextPrefix);
    nexus.AdvanceTime(kNetDataUpdateTime);
    VerifyOrQuit(!HasDhcpAddress(client, nextPrefix));

    SuccessOrQuit(otUdpRemoveReceiver(&server1.GetInstance(), &receiver));
}

void TestDhcp6ClientPrefixWithdrawalWithAssignedAddress(void)
{
    // Validate that the DHCPv6 client keeps an assigned address and
    // closes its socket when another prefix is withdrawn while the
    // client is still soliciting an address for it.

    Core          nexus;
    Node         &server = nexus.CreateNode();
    Node         &client = nexus.CreateNode();
    ServerFilter  filter = {false, 0};
    otUdpReceiver receiver;

    Log("---------------------------------------------------------------------------------------");
    Log("TestDhcp6ClientPrefixWithdrawalWithAssignedAddress");

    nexus.AdvanceTime(0);

    server.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(server.Get<Mle::Mle>().IsLeader());

    client.Join(server);
    nexus.AdvanceTime(kAttachTime);
    VerifyOrQuit(client.Get<Mle::Mle>().IsAttached());

    receiver.mNext    = nullptr;
    receiver.mHandler = HandleServerUdp;
    receiver.mContext = &filter;
    SuccessOrQuit(otUdpAddReceiver(&server.GetInstance(), &receiver));

    Log("Add a prefix and check that the client gets an address and closes its socket");
    AddDhcpPrefix(server, kPrefixB);
    nexus.AdvanceTime(kAssignTime);
    VerifyOrQuit(HasDhcpAddress(client, kPrefixB));
    VerifyOrQuit(!client.Get<Ip6::Udp>().IsPortInUse(Dhcp6::kDhcpClientPort));

    Log("Add another prefix, its server does not answer");
    filter.mDropSolicits = true;
    AddDhcpPrefix(server, kPrefixA);
    nexus.AdvanceTime(kNetDataUpdateTime);
    VerifyOrQuit(filter.mNumDropped > 0);
    VerifyOrQuit(!HasDhcpAddress(client, kPrefixA));
    VerifyOrQuit(client.Get<Ip6::Udp>().IsPortInUse(Dhcp6::kDhcpClientPort));

    Log("Withdraw it while the client is soliciting, nothing is left to solicit");
    RemoveDhcpPrefix(server, kPrefixA);
    nexus.AdvanceTime(kNetDataUpdateTime);
    VerifyOrQuit(HasDhcpAddress(client, kPrefixB));
    VerifyOrQuit(!client.Get<Ip6::Udp>().IsPortInUse(Dhcp6::kDhcpClientPort));

    Log("Check that the client can get an address for the prefix when it is added again");
    filter.mDropSolicits = false;
    AddDhcpPrefix(server, kPrefixA);
    nexus.AdvanceTime(kAssignTime);
    VerifyOrQuit(HasDhcpAddress(client, kPrefixA));
    VerifyOrQuit(HasDhcpAddress(client, kPrefixB));
    VerifyOrQuit(!client.Get<Ip6::Udp>().IsPortInUse(Dhcp6::kDhcpClientPort));

    SuccessOrQuit(otUdpRemoveReceiver(&server.GetInstance(), &receiver));
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestDhcp6ClientPrefixWithdrawal(ot::Nexus::kSamePrefix);
    ot::Nexus::TestDhcp6ClientPrefixWithdrawal(ot::Nexus::kNewPrefix);
    ot::Nexus::TestDhcp6ClientPrefixWithdrawal(ot::Nexus::kNewPrefixOtherServer);
    ot::Nexus::TestDhcp6ClientPrefixWithdrawalWithAssignedAddress();
    printf("All tests passed\n");
    return 0;
}
