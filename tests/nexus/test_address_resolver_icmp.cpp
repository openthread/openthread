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

#include "border_router/br_types.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "thread/address_resolver.hpp"
#include "thread/router_table.hpp"
#include "thread/thread_netif.hpp"

namespace ot {
namespace Nexus {

// Return a normal ICMP error for the actual echo request, using the test node's assigned addresses.
struct ErrorResponder
{
    Node            &mNode;
    Ip6::MessageInfo mErrorInfo;

    static void HandleRequest(void *aContext, otMessage *aMessage, const otMessageInfo *, const otIcmp6Header *aHeader)
    {
        ErrorResponder &responder = *static_cast<ErrorResponder *>(aContext);

        if (AsCoreType(aHeader).GetType() == Ip6::Icmp6Header::kTypeEchoRequest)
        {
            SuccessOrQuit(responder.mNode.Get<Ip6::Icmp>().SendError(Ip6::Icmp6Header::kTypeDstUnreach,
                                                                     Ip6::Icmp6Header::kCodeDstUnreachNoRoute,
                                                                     responder.mErrorInfo, AsCoreType(aMessage)));
        }
    }
};

static void RecordError(void *aContext, otMessage *, const otMessageInfo *aInfo, const otIcmp6Header *aHeader)
{
    if ((AsCoreType(aHeader).GetType() == Ip6::Icmp6Header::kTypeDstUnreach) &&
        (AsCoreType(aHeader).GetCode() == Ip6::Icmp6Header::kCodeDstUnreachNoRoute))
    {
        *static_cast<Ip6::MessageInfo *>(aContext) = AsCoreType(aInfo);
    }
}

void TestAddressResolverIcmp(void)
{
    Core                            nexus;
    Node                           &leader = nexus.CreateNode();
    Node                           &relay  = nexus.CreateNode();
    Node                           &router = nexus.CreateNode();
    NetworkData::OnMeshPrefixConfig config;
    Ip6::Netif::UnicastAddress      local;
    Ip6::Netif::UnicastAddress      remote;
    Ip6::MessageInfo                received;
    Ip6::Icmp::Handler              observer(RecordError, &received);

    AllowLinkBetween(leader, relay);
    AllowLinkBetween(relay, router);
    nexus.AdvanceTime(0);
    leader.Form();
    nexus.AdvanceTime(13000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    config.Clear();
    SuccessOrQuit(config.GetPrefix().FromString("fd00:db8:1::/64"));
    config.mPreferred = true;
    config.mOnMesh    = true;
    config.mStable    = true;
    config.mSlaac     = true;
    VerifyOrQuit(BorderRouter::IsValidOmrPrefix(config));
    SuccessOrQuit(leader.Get<NetworkData::Local>().AddOnMeshPrefix(config));
    leader.Get<NetworkData::Notifier>().HandleServerDataUpdated();
    relay.Join(leader, Node::kAsFtd);
    nexus.AdvanceTime(200000);
    VerifyOrQuit(relay.Get<Mle::Mle>().IsRouter());
    router.Join(relay, Node::kAsFtd);
    nexus.AdvanceTime(200000);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    const uint16_t rloc = router.Get<Mle::Mle>().GetRloc16();
    VerifyOrQuit(leader.Get<RouterTable>().GetNextHop(rloc) == relay.Get<Mle::Mle>().GetRloc16());
    local.InitAsSlaacOrigin(OT_IP6_PREFIX_BITSIZE, true);
    remote.InitAsSlaacOrigin(OT_IP6_PREFIX_BITSIZE, true);
    SuccessOrQuit(local.GetAddress().FromString("fd00:db8:1::1"));
    SuccessOrQuit(remote.GetAddress().FromString("fd00:db8:1::2"));
    SuccessOrQuit(leader.Get<ThreadNetif>().AddExternalUnicastAddress(local));
    SuccessOrQuit(router.Get<ThreadNetif>().AddExternalUnicastAddress(remote));
    nexus.AdvanceTime(1000);

    const Ip6::Address &eid      = remote.GetAddress();
    AddressResolver    &resolver = leader.Get<AddressResolver>();
    nexus.SendAndVerifyEchoRequest(leader, eid);
    VerifyOrQuit(resolver.LookUp(eid) == rloc);

    Log("Keep the mapping when either endpoint of an error is not an RLOC");
    Ip6::Address leaderAloc;
    leader.Get<Mle::Mle>().ComposeLeaderAloc(leaderAloc);
    ErrorResponder     responder{router, {}};
    Ip6::Icmp::Handler handler(ErrorResponder::HandleRequest, &responder);
    SuccessOrQuit(leader.Get<Ip6::Icmp>().RegisterHandler(observer));
    SuccessOrQuit(router.Get<Ip6::Icmp>().RegisterHandler(handler));
    const otIcmp6EchoMode echoMode = router.Get<Ip6::Icmp>().GetEchoMode();
    router.Get<Ip6::Icmp>().SetEchoMode(OT_ICMP6_ECHO_HANDLER_DISABLED);

    auto verifyMappingPreserved = [&](const Ip6::Address &aSource, const Ip6::Address &aDestination) {
        received = Ip6::MessageInfo();
        responder.mErrorInfo.SetSockAddr(aSource);
        responder.mErrorInfo.SetPeerAddr(aDestination);
        nexus.SendAndVerifyNoEchoResponse(leader, eid);
        VerifyOrQuit(received.GetPeerAddr() == aSource);
        VerifyOrQuit(received.GetSockAddr() == aDestination);
        VerifyOrQuit(resolver.LookUp(eid) == rloc);
    };

    verifyMappingPreserved(eid, leader.Get<Mle::Mle>().GetMeshLocalRloc());
    verifyMappingPreserved(router.Get<Mle::Mle>().GetMeshLocalRloc(), local.GetAddress());
    verifyMappingPreserved(router.Get<Mle::Mle>().GetMeshLocalEid(), leader.Get<Mle::Mle>().GetMeshLocalRloc());
    verifyMappingPreserved(router.Get<Mle::Mle>().GetMeshLocalRloc(), leaderAloc);

    SuccessOrQuit(router.Get<Ip6::Icmp>().UnregisterHandler(handler));

    router.Get<Ip6::Icmp>().SetEchoMode(echoMode);

    Log("Remove the stale mapping after a real multi-hop forwarding error");
    SuccessOrQuit(router.Get<ThreadNetif>().RemoveExternalUnicastAddress(eid));
    VerifyOrQuit(resolver.LookUp(eid) == rloc);
    nexus.SendAndVerifyNoEchoResponse(leader, eid);
    VerifyOrQuit(received.GetPeerAddr() == router.Get<Mle::Mle>().GetMeshLocalRloc());
    VerifyOrQuit(received.GetSockAddr() == leader.Get<Mle::Mle>().GetMeshLocalRloc());
    VerifyOrQuit(resolver.LookUp(eid) == Mle::kInvalidRloc16);
    SuccessOrQuit(leader.Get<Ip6::Icmp>().UnregisterHandler(observer));

    Log("Resolve the address again after it is restored");
    SuccessOrQuit(router.Get<ThreadNetif>().AddExternalUnicastAddress(remote));
    nexus.SendAndVerifyEchoRequest(leader, eid);
    VerifyOrQuit(resolver.LookUp(eid) == rloc);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestAddressResolverIcmp();
    printf("All tests passed\n");
    return 0;
}
