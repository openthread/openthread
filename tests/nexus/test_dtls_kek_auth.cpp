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

#include <openthread/commissioner.h>

#include "meshcop/border_agent.hpp"
#include "meshcop/border_agent_ephemeral_key.hpp"
#include "meshcop/commissioner.hpp"
#include "meshcop/joiner.hpp"
#include "meshcop/joiner_router.hpp"
#include "meshcop/secure_transport.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "thread/key_manager.hpp"

namespace ot {
namespace Nexus {

typedef MeshCoP::Dtls Dtls;

static constexpr uint32_t kFormTime         = 13 * Time::kOneSecondInMsec;
static constexpr uint32_t kAttachRouterTime = 180 * Time::kOneSecondInMsec;
static constexpr uint16_t kJoinerPort       = 49153;
static constexpr uint16_t kTestDtlsPort     = 23456;
static const char         kPskd[]           = "AUTHPK1";

static const uint8_t kValidPsk[]  = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
static const uint8_t kWrongPsk[]  = {0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00, 0x11};
static const uint8_t kWrongPskc[] = {0xde, 0xad, 0xbe, 0xef, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

static otError sJoinerResult = OT_ERROR_PENDING;
static bool    sJoinerDone   = false;

static void HandleJoinerComplete(otError aError, void *)
{
    sJoinerResult = aError;
    sJoinerDone   = true;
}

static void SetSentinelKek(Node &aNode, Kek &aOutKek)
{
    memset(aOutKek.m8, 0x5A, sizeof(aOutKek.m8));
    aNode.Get<KeyManager>().SetKek(aOutKek);
    VerifyOrQuit(aNode.Get<KeyManager>().IsKekSet());
}

static void VerifyKekEquals(Node &aNode, const Kek &aExpected)
{
    Kek actual;

    VerifyOrQuit(aNode.Get<KeyManager>().IsKekSet());
    aNode.Get<KeyManager>().ExtractKek(actual);
    VerifyOrQuit(memcmp(actual.m8, aExpected.m8, sizeof(actual.m8)) == 0);
}

// Unauthenticated wrong-PSK DTLS handshakes (single and repeated), post-failure session cleanup,
// and authenticated non-KEK Border Agent (PSKc and ephemeral-key) sessions must all leave
// Border Agent KeyManager::mKek unchanged (both unset and sentinel KEK).
void TestUnauthInfraIfAndCleanup(void)
{
    Core  nexus;
    Node &br    = nexus.CreateNode();
    Node &rogue = nexus.CreateNode();
    Node &comm  = nexus.CreateNode();
    Kek   origKek;
    Pskc  pskc;

    br.SetName("BR");
    rogue.SetName("ROGUE_LAN");
    comm.SetName("EXT_COMM");
    nexus.AdvanceTime(0);

    br.Form();
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(br.Get<Mle::Mle>().IsLeader());
    VerifyOrQuit(br.Get<MeshCoP::BorderAgent::Manager>().IsRunning());

    Ip6::SockAddr dst;
    dst.SetAddress(br.mInfraIf.GetLinkLocalAddress());
    dst.SetPort(br.Get<MeshCoP::BorderAgent::Manager>().GetUdpPort());

    br.Get<KeyManager>().GetPskc(pskc);

    // 1) Initial unset KEK remains unset after wrong-PSK probe.
    VerifyOrQuit(!br.Get<KeyManager>().IsKekSet());
    SuccessOrQuit(rogue.Get<Tmf::SecureAgent>().SetPsk(kWrongPskc, sizeof(kWrongPskc)));
    SuccessOrQuit(rogue.Get<Tmf::SecureAgent>().Open(0));
    SuccessOrQuit(rogue.Get<Tmf::SecureAgent>().Connect(dst));
    nexus.AdvanceTime(1500);

    VerifyOrQuit(!rogue.Get<Tmf::SecureAgent>().IsConnected());
    VerifyOrQuit(!br.Get<KeyManager>().IsKekSet());
    rogue.Get<Tmf::SecureAgent>().Close();
    nexus.AdvanceTime(3000);
    VerifyOrQuit(!br.Get<KeyManager>().IsKekSet());
    VerifyOrQuit(br.Get<MeshCoP::BorderAgent::Manager>().GetCounters().mPskcSecureSessionFailures == 1);

    // 2) Authenticated Border Agent PSKc session must leave unset KEK unset.
    SuccessOrQuit(comm.Get<Tmf::SecureAgent>().SetPsk(pskc.m8, Pskc::kSize));
    SuccessOrQuit(comm.Get<Tmf::SecureAgent>().Open(0));
    SuccessOrQuit(comm.Get<Tmf::SecureAgent>().Connect(dst));
    nexus.AdvanceTime(1500);
    VerifyOrQuit(comm.Get<Tmf::SecureAgent>().IsConnected());
    VerifyOrQuit(br.Get<MeshCoP::BorderAgent::Manager>().GetCounters().mPskcSecureSessionSuccesses == 1);
    VerifyOrQuit(!br.Get<KeyManager>().IsKekSet());
    comm.Get<Tmf::SecureAgent>().Disconnect();
    nexus.AdvanceTime(3000);
    comm.Get<Tmf::SecureAgent>().Close();

    // 3) Active sentinel KEK remains intact immediately and after session cleanup across 5 repeated
    //    wrong-PSK probes, followed by authenticated Border Agent PSKc and ePSKc sessions.
    SetSentinelKek(br, origKek);

    for (uint8_t i = 0; i < 5; i++)
    {
        uint8_t badPskc[sizeof(kWrongPskc)];

        memcpy(badPskc, kWrongPskc, sizeof(badPskc));
        badPskc[0] ^= i;

        SuccessOrQuit(rogue.Get<Tmf::SecureAgent>().SetPsk(badPskc, sizeof(badPskc)));
        SuccessOrQuit(rogue.Get<Tmf::SecureAgent>().Open(0));
        SuccessOrQuit(rogue.Get<Tmf::SecureAgent>().Connect(dst));
        nexus.AdvanceTime(1500);

        VerifyOrQuit(!rogue.Get<Tmf::SecureAgent>().IsConnected());
        VerifyKekEquals(br, origKek);

        rogue.Get<Tmf::SecureAgent>().Close();
        nexus.AdvanceTime(6000);
        VerifyKekEquals(br, origKek);
    }

    VerifyOrQuit(br.Get<MeshCoP::BorderAgent::Manager>().GetCounters().mPskcSecureSessionFailures == 6);

    SuccessOrQuit(comm.Get<Tmf::SecureAgent>().SetPsk(pskc.m8, Pskc::kSize));
    SuccessOrQuit(comm.Get<Tmf::SecureAgent>().Open(0));
    SuccessOrQuit(comm.Get<Tmf::SecureAgent>().Connect(dst));
    nexus.AdvanceTime(1500);
    VerifyOrQuit(comm.Get<Tmf::SecureAgent>().IsConnected());
    VerifyOrQuit(br.Get<MeshCoP::BorderAgent::Manager>().GetCounters().mPskcSecureSessionSuccesses == 2);
    VerifyKekEquals(br, origKek);
    comm.Get<Tmf::SecureAgent>().Disconnect();
    nexus.AdvanceTime(3000);
    comm.Get<Tmf::SecureAgent>().Close();
    VerifyKekEquals(br, origKek);

#if OPENTHREAD_CONFIG_BORDER_AGENT_EPHEMERAL_KEY_ENABLE
    {
        static const char kEpskcKey[] = "12345678";
        Ip6::SockAddr     epskcDst;

        br.Get<MeshCoP::BorderAgent::EphemeralKeyManager>().SetEnabled(true);
        SuccessOrQuit(br.Get<MeshCoP::BorderAgent::EphemeralKeyManager>().Start(kEpskcKey, 0, 0));
        VerifyOrQuit(br.Get<MeshCoP::BorderAgent::EphemeralKeyManager>().GetState() ==
                     MeshCoP::BorderAgent::EphemeralKeyManager::kStateStarted);

        epskcDst.SetAddress(br.mInfraIf.GetLinkLocalAddress());
        epskcDst.SetPort(br.Get<MeshCoP::BorderAgent::EphemeralKeyManager>().GetUdpPort());

        SuccessOrQuit(
            comm.Get<Tmf::SecureAgent>().SetPsk(reinterpret_cast<const uint8_t *>(kEpskcKey), sizeof(kEpskcKey) - 1));
        SuccessOrQuit(comm.Get<Tmf::SecureAgent>().Open(0));
        SuccessOrQuit(comm.Get<Tmf::SecureAgent>().Connect(epskcDst));
        nexus.AdvanceTime(1500);

        VerifyOrQuit(comm.Get<Tmf::SecureAgent>().IsConnected());
        VerifyOrQuit(br.Get<MeshCoP::BorderAgent::EphemeralKeyManager>().GetState() ==
                     MeshCoP::BorderAgent::EphemeralKeyManager::kStateConnected);
        VerifyKekEquals(br, origKek);

        comm.Get<Tmf::SecureAgent>().Disconnect();
        nexus.AdvanceTime(3000);
        comm.Get<Tmf::SecureAgent>().Close();
        br.Get<MeshCoP::BorderAgent::EphemeralKeyManager>().Stop();
        VerifyKekEquals(br, origKek);
    }
#endif // OPENTHREAD_CONFIG_BORDER_AGENT_EPHEMERAL_KEY_ENABLE
}

// Legitimate 1-hop and 2-hop Joiner commissioning succeed even when unauthenticated wrong-PSK probes
// and authenticated Border Agent PSKc sessions connect at the exact millisecond BR enters its active KEK window.
void TestLegitAndTimedTwoHopCommissioning(void)
{
    // 1-hop control + concurrent unauth probing
    {
        Core  nexus;
        Node &br     = nexus.CreateNode();
        Node &joiner = nexus.CreateNode();
        Node &rogue  = nexus.CreateNode();

        br.SetName("BR_1HOP");
        joiner.SetName("JOINER_1HOP");
        rogue.SetName("ROGUE_1HOP");
        nexus.AdvanceTime(0);

        br.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(br.Get<Mle::Mle>().IsLeader());

        uint8_t channel = br.Get<Mac::Mac>().GetPanChannel();
        SuccessOrQuit(br.Get<MeshCoP::Commissioner>().Start(nullptr, nullptr, nullptr));
        nexus.AdvanceTime(Time::kOneSecondInMsec);
        SuccessOrQuit(br.Get<MeshCoP::Commissioner>().AddJoinerAny(kPskd, 120));
        br.Get<MeshCoP::JoinerRouter>().SetJoinerUdpPort(kJoinerPort);

        joiner.Get<ThreadNetif>().Up();
        SuccessOrQuit(joiner.Get<Mac::Mac>().SetPanChannel(channel));
        joiner.Get<Mac::Mac>().SetSupportedChannelMask(Mac::ChannelMask(1 << channel));
        joiner.AllowList(br);
        SuccessOrQuit(joiner.Get<MeshCoP::Seeker>().SetUdpPort(kJoinerPort));

        sJoinerDone   = false;
        sJoinerResult = OT_ERROR_PENDING;
        SuccessOrQuit(joiner.Get<MeshCoP::Joiner>().Start(kPskd, nullptr, nullptr, nullptr, nullptr, nullptr,
                                                          HandleJoinerComplete, nullptr));

        Ip6::SockAddr dst;
        dst.SetAddress(br.mInfraIf.GetLinkLocalAddress());
        dst.SetPort(br.Get<MeshCoP::BorderAgent::Manager>().GetUdpPort());

        for (uint16_t tick = 0; (tick < 200) && !sJoinerDone; tick++)
        {
            if (tick % 4 == 0)
            {
                rogue.Get<Tmf::SecureAgent>().Close();
                SuccessOrQuit(rogue.Get<Tmf::SecureAgent>().SetPsk(kWrongPskc, sizeof(kWrongPskc)));
                SuccessOrQuit(rogue.Get<Tmf::SecureAgent>().Open(0));
                IgnoreError(rogue.Get<Tmf::SecureAgent>().Connect(dst));
            }
            nexus.AdvanceTime(25);
        }

        nexus.AdvanceTime(5 * Time::kOneSecondInMsec);
        VerifyOrQuit(sJoinerDone);
        VerifyOrQuit(sJoinerResult == OT_ERROR_NONE);

        NetworkKey brNetKey;
        NetworkKey joinerNetKey;
        br.Get<KeyManager>().GetNetworkKey(brNetKey);
        joiner.Get<KeyManager>().GetNetworkKey(joinerNetKey);
        VerifyOrQuit(brNetKey == joinerNetKey);
        VerifyOrQuit(!br.Get<KeyManager>().IsKekSet());
    }

    // 2-hop Joiner <-> JoinerRouter <-> BR[Commissioner + BorderAgent] timed attack at SetKek() window
    {
        Core  nexus;
        Node &br      = nexus.CreateNode();
        Node &jr      = nexus.CreateNode();
        Node &joiner  = nexus.CreateNode();
        Node &rogue   = nexus.CreateNode();
        Node &extComm = nexus.CreateNode();
        Pskc  pskc;

        br.SetName("BR_2HOP");
        jr.SetName("JR_2HOP");
        joiner.SetName("JOINER_2HOP");
        rogue.SetName("ROGUE_2HOP");
        extComm.SetName("COMM_2HOP");
        nexus.AdvanceTime(0);

        br.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(br.Get<Mle::Mle>().IsLeader());
        br.Get<KeyManager>().GetPskc(pskc);

        jr.Join(br, Node::kAsFtd);
        nexus.AdvanceTime(kAttachRouterTime);
        VerifyOrQuit(jr.Get<Mle::Mle>().IsRouter());

        uint8_t channel = br.Get<Mac::Mac>().GetPanChannel();
        SuccessOrQuit(br.Get<MeshCoP::Commissioner>().Start(nullptr, nullptr, nullptr));
        nexus.AdvanceTime(Time::kOneSecondInMsec);
        SuccessOrQuit(br.Get<MeshCoP::Commissioner>().AddJoinerAny(kPskd, 120));
        br.Get<MeshCoP::JoinerRouter>().SetJoinerUdpPort(kJoinerPort);
        jr.Get<MeshCoP::JoinerRouter>().SetJoinerUdpPort(kJoinerPort);
        nexus.AdvanceTime(2 * Time::kOneSecondInMsec);

        joiner.Get<ThreadNetif>().Up();
        SuccessOrQuit(joiner.Get<Mac::Mac>().SetPanChannel(channel));
        joiner.Get<Mac::Mac>().SetSupportedChannelMask(Mac::ChannelMask(1 << channel));
        joiner.AllowList(jr);
        SuccessOrQuit(joiner.Get<MeshCoP::Seeker>().SetUdpPort(kJoinerPort));

        Ip6::SockAddr dst;
        dst.SetAddress(br.mInfraIf.GetLinkLocalAddress());
        dst.SetPort(br.Get<MeshCoP::BorderAgent::Manager>().GetUdpPort());

        sJoinerDone   = false;
        sJoinerResult = OT_ERROR_PENDING;
        SuccessOrQuit(joiner.Get<MeshCoP::Joiner>().Start(kPskd, nullptr, nullptr, nullptr, nullptr, nullptr,
                                                          HandleJoinerComplete, nullptr));

        bool fired      = false;
        bool prevKekSet = br.Get<KeyManager>().IsKekSet();

        for (uint32_t t = 0; (t < 20000) && !sJoinerDone; t++)
        {
            bool curKekSet = br.Get<KeyManager>().IsKekSet();

            if (!prevKekSet && curKekSet && !fired)
            {
                SuccessOrQuit(rogue.Get<Tmf::SecureAgent>().SetPsk(kWrongPskc, sizeof(kWrongPskc)));
                SuccessOrQuit(rogue.Get<Tmf::SecureAgent>().Open(0));
                SuccessOrQuit(rogue.Get<Tmf::SecureAgent>().Connect(dst));

                SuccessOrQuit(extComm.Get<Tmf::SecureAgent>().SetPsk(pskc.m8, Pskc::kSize));
                SuccessOrQuit(extComm.Get<Tmf::SecureAgent>().Open(0));
                SuccessOrQuit(extComm.Get<Tmf::SecureAgent>().Connect(dst));
                fired = true;
            }

            prevKekSet = curKekSet;
            nexus.AdvanceTime(1);
        }

        VerifyOrQuit(fired);
        VerifyOrQuit(sJoinerDone);
        VerifyOrQuit(sJoinerResult == OT_ERROR_NONE);

        NetworkKey brNetKey;
        NetworkKey joinerNetKey;
        br.Get<KeyManager>().GetNetworkKey(brNetKey);
        joiner.Get<KeyManager>().GetNetworkKey(joinerNetKey);
        VerifyOrQuit(brNetKey == joinerNetKey);
        nexus.AdvanceTime(3000);
        VerifyOrQuit(extComm.Get<Tmf::SecureAgent>().IsConnected());
        VerifyOrQuit(br.Get<MeshCoP::BorderAgent::Manager>().GetCounters().mPskcSecureSessionSuccesses >= 1);
        VerifyOrQuit(br.Get<MeshCoP::BorderAgent::Manager>().GetCounters().mPskcSecureSessionFailures >= 1);
        extComm.Get<Tmf::SecureAgent>().Close();
    }
}

namespace {

class SingleSessionDtlsNode : public InstanceLocator, public Dtls::Transport, public Dtls::Session
{
public:
    explicit SingleSessionDtlsNode(Node &aNode, bool aEnableKekUpdate = true)
        : InstanceLocator(aNode.GetInstance())
        , Dtls::Transport(aNode.GetInstance(), kWithLinkSecurity)
        , Dtls::Session(static_cast<Dtls::Transport &>(*this))
    {
        if (aEnableKekUpdate)
        {
            EnableKekUpdate();
        }
        SetAcceptCallback(HandleAccept, this);
    }

private:
    static MeshCoP::SecureSession *HandleAccept(void *aContext, const Ip6::MessageInfo &aMessageInfo)
    {
        OT_UNUSED_VARIABLE(aMessageInfo);
        SingleSessionDtlsNode *self = static_cast<SingleSessionDtlsNode *>(aContext);
        return self->IsSessionInUse() ? nullptr : static_cast<Dtls::Session *>(self);
    }
};

#if OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
struct RelayCtx
{
    Dtls::Transport *mServer          = nullptr;
    Dtls::Transport *mClient          = nullptr;
    Ip6::MessageInfo mClientPeer      = {};
    Ip6::MessageInfo mServerPeer      = {};
    MessageQueue     mToServer        = {};
    MessageQueue     mToClient        = {};
    bool             mDropAfterExport = false;
};

static Error RelayClientToServer(void *aContext, OwnedPtr<Message> &&aMessage, const Ip6::MessageInfo &aMessageInfo)
{
    OT_UNUSED_VARIABLE(aMessageInfo);

    RelayCtx         *ctx = static_cast<RelayCtx *>(aContext);
    OwnedPtr<Message> message(aMessage.PassOwnership());

    VerifyOrQuit(message != nullptr);
    ctx->mToServer.Enqueue(message.PassOwnership());
    return kErrorNone;
}

static Error RelayServerToClient(void *aContext, OwnedPtr<Message> &&aMessage, const Ip6::MessageInfo &aMessageInfo)
{
    OT_UNUSED_VARIABLE(aMessageInfo);

    RelayCtx         *ctx = static_cast<RelayCtx *>(aContext);
    OwnedPtr<Message> message(aMessage.PassOwnership());

    VerifyOrQuit(message != nullptr);

    if (!ctx->mDropAfterExport)
    {
        ctx->mToClient.Enqueue(message.PassOwnership());
    }

    return kErrorNone;
}

static uint32_t sKeyExportCounter = 0;

static void PumpRelay(Core &aNexus, RelayCtx &aCtx, bool aDropServerOnceExported)
{
    for (uint16_t round = 0; round < 32; round++)
    {
        bool didWork = false;

        while (aCtx.mToServer.GetHead() != nullptr)
        {
            Message *msg = aCtx.mToServer.GetHead();
            aCtx.mToServer.Dequeue(*msg);
            if (aDropServerOnceExported && (sKeyExportCounter > 0))
            {
                aCtx.mDropAfterExport = true;
            }
            aCtx.mServer->HandleReceive(*msg, aCtx.mClientPeer);
            msg->Free();
            didWork = true;
        }

        while (aCtx.mToClient.GetHead() != nullptr)
        {
            Message *msg = aCtx.mToClient.GetHead();
            aCtx.mToClient.Dequeue(*msg);
            aCtx.mClient->HandleReceive(*msg, aCtx.mServerPeer);
            msg->Free();
            if (aDropServerOnceExported && (sKeyExportCounter > 0))
            {
                aCtx.mDropAfterExport = true;
                aCtx.mToClient.DequeueAndFreeAll();
                break;
            }
            didWork = true;
        }

        aNexus.AdvanceTime(1);

        if (!didWork)
        {
            break;
        }
    }
}

static void IncrementKeyExportCounter(void *,
                                      mbedtls_ssl_key_export_type aType,
                                      const unsigned char *,
                                      size_t,
                                      const unsigned char[MeshCoP::SecureTransport::kSecureTransportRandomBufferSize],
                                      const unsigned char[MeshCoP::SecureTransport::kSecureTransportRandomBufferSize],
                                      mbedtls_tls_prf_types)
{
    if (aType == MBEDTLS_SSL_KEY_EXPORT_TLS12_MASTER_SECRET)
    {
        sKeyExportCounter++;
    }
}
#endif // OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT

class MultiSessionServer : public InstanceLocator, public Dtls::Transport
{
public:
    class HeapSession : public Dtls::Session, public Heap::Allocatable<HeapSession>
    {
        friend Heap::Allocatable<HeapSession>;

    private:
        explicit HeapSession(Dtls::Transport &aTransport)
            : Dtls::Session(aTransport)
        {
            sActiveCount++;
        }
    };

    explicit MultiSessionServer(Node &aNode, bool aEnableKekUpdate = true)
        : InstanceLocator(aNode.GetInstance())
        , Dtls::Transport(aNode.GetInstance(), kWithLinkSecurity)
    {
        if (aEnableKekUpdate)
        {
            EnableKekUpdate();
        }
        SetAcceptCallback(HandleAccept, this);
        SetRemoveSessionCallback(HandleRemove, this);
    }

    static uint32_t sActiveCount;

private:
    static MeshCoP::SecureSession *HandleAccept(void *aContext, const Ip6::MessageInfo &aMessageInfo)
    {
        OT_UNUSED_VARIABLE(aMessageInfo);
        MultiSessionServer *server = static_cast<MultiSessionServer *>(aContext);
        return HeapSession::Allocate(*server);
    }

    static void HandleRemove(void *aContext, MeshCoP::SecureSession &aSession)
    {
        OT_UNUSED_VARIABLE(aContext);
        VerifyOrQuit(sActiveCount > 0);
        static_cast<HeapSession &>(aSession).Free();
        sActiveCount--;
    }
};

uint32_t MultiSessionServer::sActiveCount = 0;

} // namespace

// Session reuse and natural DTLS handshake timeout (~116s cumulative 8s..60s backoff) discard pending KEKs.
void TestSessionReuseAndTimeout(void)
{
    Core  nexus;
    Node &nodeServer = nexus.CreateNode();
    Node &nodeBad    = nexus.CreateNode();
    Node &nodeGood   = nexus.CreateNode();
    Kek   origKek;

    nodeServer.SetName("SRV");
    nodeBad.SetName("BAD");
    nodeGood.SetName("GOOD");
    nexus.AdvanceTime(0);

    nodeServer.Form();
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(nodeServer.Get<Mle::Mle>().IsLeader());

    Ip6::SockAddr serverSock;
    serverSock.Clear();
    serverSock.SetAddress(nodeServer.Get<Mle::Mle>().GetMeshLocalRloc());
    serverSock.SetPort(kTestDtlsPort);

    nodeBad.Join(nodeServer, Node::kAsFed);
    nodeGood.Join(nodeServer, Node::kAsFed);
    nexus.AdvanceTime(15 * Time::kOneSecondInMsec);
    VerifyOrQuit(nodeBad.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(nodeGood.Get<Mle::Mle>().IsChild());

    SingleSessionDtlsNode server(nodeServer);
    SuccessOrQuit(server.SetPsk(kValidPsk, sizeof(kValidPsk)));
    SuccessOrQuit(server.Open(kTestDtlsPort));

    // 1) Failed wrong-PSK handshake leaves sentinel KEK intact, followed by valid handshake
    //    committing the exact valid KEK matching nodeGood.
    SetSentinelKek(nodeServer, origKek);

    {
        SingleSessionDtlsNode badClient(nodeBad);
        SuccessOrQuit(badClient.SetPsk(kWrongPsk, sizeof(kWrongPsk)));
        SuccessOrQuit(badClient.Open(0));
        SuccessOrQuit(badClient.Connect(serverSock));
        nexus.AdvanceTime(2 * Time::kOneSecondInMsec);
        VerifyOrQuit(!badClient.IsConnected());
        VerifyOrQuit(!server.IsConnected());
        VerifyKekEquals(nodeServer, origKek);
        badClient.Close();
        nexus.AdvanceTime(3 * Time::kOneSecondInMsec);
        VerifyKekEquals(nodeServer, origKek);
    }

    {
        SingleSessionDtlsNode goodClient(nodeGood);
        Kek                   serverKek;
        Kek                   clientKek;

        SuccessOrQuit(goodClient.SetPsk(kValidPsk, sizeof(kValidPsk)));
        SuccessOrQuit(goodClient.Open(0));
        SuccessOrQuit(goodClient.Connect(serverSock));
        nexus.AdvanceTime(2 * Time::kOneSecondInMsec);
        VerifyOrQuit(goodClient.IsConnected());
        VerifyOrQuit(server.IsConnected());

        nodeServer.Get<KeyManager>().ExtractKek(serverKek);
        nodeGood.Get<KeyManager>().ExtractKek(clientKek);
        VerifyOrQuit(memcmp(serverKek.m8, clientKek.m8, sizeof(serverKek.m8)) == 0);
        VerifyOrQuit(memcmp(serverKek.m8, origKek.m8, sizeof(serverKek.m8)) != 0);

        goodClient.Disconnect();
        nexus.AdvanceTime(3 * Time::kOneSecondInMsec);
        goodClient.Close();
    }

#if OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
    // 2) Drive explicit natural DTLS handshake timeout (8s..60s backoff, ~116s total) on client after
    //    key export (server final flight dropped).
    server.Close();
    nexus.AdvanceTime(3 * Time::kOneSecondInMsec);

    {
        SingleSessionDtlsNode deadServer(nodeServer);
        SingleSessionDtlsNode client(nodeGood);
        RelayCtx              relay;

        relay.mServer          = &deadServer;
        relay.mClient          = &client;
        relay.mDropAfterExport = false;
        SuccessOrQuit(relay.mClientPeer.GetPeerAddr().FromString("fe80::2"));
        relay.mClientPeer.SetPeerPort(34568);
        relay.mServerPeer.SetPeerAddr(serverSock.GetAddress());
        relay.mServerPeer.SetPeerPort(serverSock.mPort);

        SetSentinelKek(nodeGood, origKek);
        sKeyExportCounter = 0;
        static_cast<MeshCoP::SecureTransport &>(client).SetKeylogCallback(IncrementKeyExportCounter, nullptr);
        SuccessOrQuit(deadServer.SetPsk(kValidPsk, sizeof(kValidPsk)));
        SuccessOrQuit(client.SetPsk(kValidPsk, sizeof(kValidPsk)));
        SuccessOrQuit(deadServer.Open(RelayServerToClient, &relay));
        SuccessOrQuit(client.Open(RelayClientToServer, &relay));

        SuccessOrQuit(client.Connect(serverSock));
        PumpRelay(nexus, relay, true);

        VerifyOrQuit(sKeyExportCounter >= 1);
        VerifyOrQuit(!client.IsConnected());
        VerifyKekEquals(nodeGood, origKek);

        // Advance past full mbedTLS DTLS handshake backoff (8s + 16s + 32s + 60s = 116s -> advance 130s)
        // and confirm natural timeout cleanup preserves KEK.
        nexus.AdvanceTime(130 * Time::kOneSecondInMsec);
        relay.mToServer.DequeueAndFreeAll();
        relay.mToClient.DequeueAndFreeAll();
        VerifyOrQuit(!client.IsConnected());
        VerifyOrQuit(!client.IsConnectionActive());
        VerifyKekEquals(nodeGood, origKek);

        client.Close();
        deadServer.Close();
    }
#else
    server.Close();
    nexus.AdvanceTime(3 * Time::kOneSecondInMsec);
#endif // OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
}

// Concurrent multi-session isolation on one Dtls::Transport server:
// Session 1 (node1, valid PSK) runs concurrently alongside Session 2 (node2, wrong PSK) and
// Session 3 (node3, aborted mid-handshake). Failing/aborted sessions must not clobber origKek or
// Session 1's pending key material; Session 1 finishes with matching client/server KEKs.
void TestMultiSessionIsolation(void)
{
    Core  nexus;
    Node &node0 = nexus.CreateNode();
    Node &node1 = nexus.CreateNode();
    Node &node2 = nexus.CreateNode();
    Node &node3 = nexus.CreateNode();
    Kek   origKek;
    Kek   kekServer;
    Kek   kekClient1;

    node0.SetName("SRV_MULTI");
    node1.SetName("CLI_VALID");
    node2.SetName("CLI_BADPSK");
    node3.SetName("CLI_CANCEL");
    nexus.AdvanceTime(0);

    node0.Form();
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(node0.Get<Mle::Mle>().IsLeader());

    node1.Join(node0, Node::kAsFed);
    node2.Join(node0, Node::kAsFed);
    node3.Join(node0, Node::kAsFed);
    nexus.AdvanceTime(15 * Time::kOneSecondInMsec);
    VerifyOrQuit(node1.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(node2.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(node3.Get<Mle::Mle>().IsChild());

    MultiSessionServer    server(node0);
    SingleSessionDtlsNode client1(node1);
    SingleSessionDtlsNode client2(node2);
    SingleSessionDtlsNode client3(node3);

    Ip6::SockAddr serverSock;
    serverSock.Clear();
    serverSock.SetAddress(node0.Get<Mle::Mle>().GetMeshLocalRloc());
    serverSock.SetPort(kTestDtlsPort);

    SuccessOrQuit(server.SetPsk(kValidPsk, sizeof(kValidPsk)));
    SuccessOrQuit(client1.SetPsk(kValidPsk, sizeof(kValidPsk)));
    SuccessOrQuit(client2.SetPsk(kWrongPsk, sizeof(kWrongPsk)));
    SuccessOrQuit(client3.SetPsk(kValidPsk, sizeof(kValidPsk)));

    SuccessOrQuit(server.Open(kTestDtlsPort));
    SuccessOrQuit(client1.Open(0));
    SuccessOrQuit(client2.Open(0));
    SuccessOrQuit(client3.Open(0));

    SetSentinelKek(node0, origKek);

    // 1) Overlapping over-the-air sessions: valid client1 + wrong-PSK client2, plus cancelled client3.
    SuccessOrQuit(client1.Connect(serverSock));
    SuccessOrQuit(client2.Connect(serverSock));

    nexus.AdvanceTime(5 * Time::kOneSecondInMsec);

    VerifyOrQuit(!client2.IsConnected());
    VerifyOrQuit(client1.IsConnected());
    VerifyOrQuit(MultiSessionServer::sActiveCount == 1);

    node0.Get<KeyManager>().ExtractKek(kekServer);
    node1.Get<KeyManager>().ExtractKek(kekClient1);
    VerifyOrQuit(memcmp(kekServer.m8, kekClient1.m8, sizeof(kekServer.m8)) == 0);
    VerifyOrQuit(memcmp(kekServer.m8, origKek.m8, sizeof(kekServer.m8)) != 0);

    client1.Disconnect();
    nexus.AdvanceTime(3 * Time::kOneSecondInMsec);
    VerifyOrQuit(MultiSessionServer::sActiveCount == 0);

    // Mid-handshake cancellation on client3 must not alter node0's committed KEK and server frees on timeout.
    SuccessOrQuit(client3.Connect(serverSock));
    for (uint16_t ms = 0; (ms < 50) && (MultiSessionServer::sActiveCount == 0); ms++)
    {
        nexus.AdvanceTime(1);
    }
    VerifyOrQuit(MultiSessionServer::sActiveCount == 1);
    VerifyOrQuit(!client3.IsConnected());
    client3.Disconnect();
    VerifyKekEquals(node0, kekServer);

    client1.Close();
    client2.Close();
    client3.Close();
    server.Close();
    nexus.AdvanceTime(3 * Time::kOneSecondInMsec);
    VerifyOrQuit(MultiSessionServer::sActiveCount == 0);

#if OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
    // 2) Deterministic interleaved pending-KEK isolation: pause valid Session A right before its
    //    ClientKeyExchange+CCS+Finished reaches server, run wrong-PSK Session B to failure on the
    //    same server transport, then resume Session A and confirm Session A commits its own KEK.
    {
        struct MuxRelay
        {
            Dtls::Transport *mServer = nullptr;
            Dtls::Transport *mCliA   = nullptr;
            Dtls::Transport *mCliB   = nullptr;
            Ip6::MessageInfo mPeerA;
            Ip6::MessageInfo mPeerB;
            Ip6::MessageInfo mServerPeer;
            MessageQueue     mToSrvA;
            MessageQueue     mToSrvB;
            MessageQueue     mToCliA;
            MessageQueue     mToCliB;
            bool             mHoldA = false;
        } mux;

        SuccessOrQuit(mux.mPeerA.GetPeerAddr().FromString("fe80::11"));
        mux.mPeerA.SetPeerPort(11111);
        SuccessOrQuit(mux.mPeerB.GetPeerAddr().FromString("fe80::22"));
        mux.mPeerB.SetPeerPort(22222);
        mux.mServerPeer.SetPeerAddr(serverSock.GetAddress());
        mux.mServerPeer.SetPeerPort(serverSock.mPort);

        MultiSessionServer    muxServer(node0);
        SingleSessionDtlsNode cliA(node1);
        SingleSessionDtlsNode cliB(node2);

        mux.mServer = &muxServer;
        mux.mCliA   = &cliA;
        mux.mCliB   = &cliB;

        auto srvTx = [](void *aCtx, OwnedPtr<Message> &&aMsg, const Ip6::MessageInfo &aInfo) -> Error {
            MuxRelay         *m = static_cast<MuxRelay *>(aCtx);
            OwnedPtr<Message> message(aMsg.PassOwnership());

            VerifyOrQuit(message != nullptr);

            if (aInfo.GetPeerAddr() == m->mPeerA.GetPeerAddr())
            {
                m->mToCliA.Enqueue(message.PassOwnership());
            }
            else if (aInfo.GetPeerAddr() == m->mPeerB.GetPeerAddr())
            {
                m->mToCliB.Enqueue(message.PassOwnership());
            }

            return kErrorNone;
        };
        auto cliATx = [](void *aCtx, OwnedPtr<Message> &&aMsg, const Ip6::MessageInfo &) -> Error {
            MuxRelay         *m = static_cast<MuxRelay *>(aCtx);
            OwnedPtr<Message> message(aMsg.PassOwnership());

            VerifyOrQuit(message != nullptr);
            m->mToSrvA.Enqueue(message.PassOwnership());
            return kErrorNone;
        };
        auto cliBTx = [](void *aCtx, OwnedPtr<Message> &&aMsg, const Ip6::MessageInfo &) -> Error {
            MuxRelay         *m = static_cast<MuxRelay *>(aCtx);
            OwnedPtr<Message> message(aMsg.PassOwnership());

            VerifyOrQuit(message != nullptr);
            m->mToSrvB.Enqueue(message.PassOwnership());
            return kErrorNone;
        };

        auto pumpMux = [&](uint16_t aRounds, bool aHoldOnExport) {
            for (uint16_t round = 0; round < aRounds; round++)
            {
                bool didWork = false;

                while (!mux.mHoldA && (mux.mToSrvA.GetHead() != nullptr))
                {
                    Message *msg = mux.mToSrvA.GetHead();
                    mux.mToSrvA.Dequeue(*msg);
                    muxServer.HandleReceive(*msg, mux.mPeerA);
                    msg->Free();
                    didWork = true;
                }

                while (mux.mToSrvB.GetHead() != nullptr)
                {
                    Message *msg = mux.mToSrvB.GetHead();
                    mux.mToSrvB.Dequeue(*msg);
                    muxServer.HandleReceive(*msg, mux.mPeerB);
                    msg->Free();
                    didWork = true;
                }

                while (mux.mToCliA.GetHead() != nullptr)
                {
                    Message *msg = mux.mToCliA.GetHead();
                    mux.mToCliA.Dequeue(*msg);
                    cliA.HandleReceive(*msg, mux.mServerPeer);
                    msg->Free();
                    if (aHoldOnExport && (sKeyExportCounter > 0))
                    {
                        mux.mHoldA = true;
                    }
                    didWork = true;
                }

                while (mux.mToCliB.GetHead() != nullptr)
                {
                    Message *msg = mux.mToCliB.GetHead();
                    mux.mToCliB.Dequeue(*msg);
                    cliB.HandleReceive(*msg, mux.mServerPeer);
                    msg->Free();
                    didWork = true;
                }

                nexus.AdvanceTime(1);

                if (!didWork)
                {
                    break;
                }
            }
        };

        SetSentinelKek(node0, origKek);
        sKeyExportCounter = 0;
        static_cast<MeshCoP::SecureTransport &>(cliA).SetKeylogCallback(IncrementKeyExportCounter, nullptr);
        SuccessOrQuit(muxServer.SetPsk(kValidPsk, sizeof(kValidPsk)));
        SuccessOrQuit(cliA.SetPsk(kValidPsk, sizeof(kValidPsk)));
        SuccessOrQuit(cliB.SetPsk(kWrongPsk, sizeof(kWrongPsk)));
        SuccessOrQuit(muxServer.Open(+srvTx, &mux));
        SuccessOrQuit(cliA.Open(+cliATx, &mux));
        SuccessOrQuit(cliB.Open(+cliBTx, &mux));

        // Phase 1: cliA exports keys after ServerHelloDone, while holding its flight to server.
        mux.mHoldA = false;
        SuccessOrQuit(cliA.Connect(serverSock));
        pumpMux(32, true);
        VerifyOrQuit(sKeyExportCounter == 1);
        VerifyOrQuit(mux.mHoldA);
        VerifyOrQuit(!cliA.IsConnected());
        VerifyKekEquals(node0, origKek);

        // Phase 2: While Session A holds staged mPendingKek on cliA (and active session on muxServer),
        // run wrong-PSK Session B to authentication failure on the same muxServer.
        SuccessOrQuit(cliB.Connect(serverSock));
        pumpMux(32, false);
        nexus.AdvanceTime(500);
        pumpMux(32, false);
        VerifyOrQuit(!cliB.IsConnected());
        VerifyKekEquals(node0, origKek);

        // Phase 3: Flush Session A's final handshake flight and confirm Session A commits its own KEK.
        mux.mHoldA = false;
        pumpMux(32, false);
        nexus.AdvanceTime(500);
        pumpMux(32, false);

        VerifyOrQuit(cliA.IsConnected());
        node0.Get<KeyManager>().ExtractKek(kekServer);
        node1.Get<KeyManager>().ExtractKek(kekClient1);
        VerifyOrQuit(memcmp(kekServer.m8, kekClient1.m8, sizeof(kekServer.m8)) == 0);
        VerifyOrQuit(memcmp(kekServer.m8, origKek.m8, sizeof(kekServer.m8)) != 0);

        cliA.Disconnect();
        cliB.Close();
        nexus.AdvanceTime(3 * Time::kOneSecondInMsec);
        pumpMux(16, false);
        cliA.Close();
        muxServer.Close();
        nexus.AdvanceTime(3 * Time::kOneSecondInMsec);
        mux.mToSrvA.DequeueAndFreeAll();
        mux.mToSrvB.DequeueAndFreeAll();
        mux.mToCliA.DequeueAndFreeAll();
        mux.mToCliB.DequeueAndFreeAll();
        VerifyOrQuit(MultiSessionServer::sActiveCount == 0);
    }
#endif // OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
}

struct CommissionerEventLog
{
    static constexpr uint8_t kMaxEvents = 32;

    otCommissionerJoinerEvent mEvents[kMaxEvents];
    uint8_t                   mCount = 0;

    static void HandleJoinerEvent(otCommissionerJoinerEvent aEvent,
                                  const otJoinerInfo       *aJoinerInfo,
                                  const otExtAddress       *aJoinerId,
                                  void                     *aContext)
    {
        OT_UNUSED_VARIABLE(aJoinerInfo);
        OT_UNUSED_VARIABLE(aJoinerId);

        CommissionerEventLog *log = static_cast<CommissionerEventLog *>(aContext);

        VerifyOrQuit(log->mCount < kMaxEvents);
        log->mEvents[log->mCount++] = aEvent;
    }

    uint8_t CountOf(otCommissionerJoinerEvent aEvent) const
    {
        uint8_t count = 0;

        for (uint8_t i = 0; i < mCount; i++)
        {
            if (mEvents[i] == aEvent)
            {
                count++;
            }
        }
        return count;
    }
};

struct PreCookieCaptureBuf
{
    uint8_t  mBytes[512];
    uint16_t mLen;
};

static Error CapturePreCookieHelloTx(void *aContext, OwnedPtr<Message> &&aMessage, const Ip6::MessageInfo &)
{
    PreCookieCaptureBuf *buf = static_cast<PreCookieCaptureBuf *>(aContext);
    OwnedPtr<Message>    message(aMessage.PassOwnership());

    VerifyOrQuit(message != nullptr);

    if (buf->mLen == 0)
    {
        buf->mLen = message->ReadBytes(0, buf->mBytes, sizeof(buf->mBytes));
    }

    return kErrorNone;
}

static void SendRelayRxTmf(Node                           &aSender,
                           const Ip6::Address             &aDestAddr,
                           uint16_t                        aJoinerPort,
                           const Ip6::InterfaceIdentifier &aJoinerIid,
                           uint16_t                        aJoinerRloc,
                           const uint8_t                  *aDtlsBytes,
                           uint16_t                        aDtlsLen)
{
    OwnedPtr<Coap::Message> message =
        aSender.Get<Tmf::Agent>().AllocateAndInitPriorityNonConfirmablePostMessage(kUriRelayRx);

    VerifyOrQuit(message != nullptr);
    SuccessOrQuit(Tlv::Append<MeshCoP::JoinerUdpPortTlv>(*message, aJoinerPort));
    SuccessOrQuit(Tlv::Append<MeshCoP::JoinerIidTlv>(*message, aJoinerIid));
    SuccessOrQuit(Tlv::Append<MeshCoP::JoinerRouterLocatorTlv>(*message, aJoinerRloc));
    SuccessOrQuit(Tlv::AppendTlv(*message, MeshCoP::Tlv::kJoinerDtlsEncapsulation, aDtlsBytes, aDtlsLen));
    SuccessOrQuit(aSender.Get<Tmf::Agent>().SendMessageTo(message.PassOwnership(), aDestAddr));
}

void TestCommissionerPreCookieJoinerLifecycle(void)
{
    Core                 nexus;
    Node                &comm   = nexus.CreateNode();
    Node                &jr     = nexus.CreateNode();
    Node                &joiner = nexus.CreateNode();
    CommissionerEventLog eventLog;

    comm.SetName("COMM");
    jr.SetName("JR");
    joiner.SetName("JOINER");
    nexus.AdvanceTime(0);

    comm.Form();
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(comm.Get<Mle::Mle>().IsLeader());

    jr.Join(comm);
    nexus.AdvanceTime(kAttachRouterTime);
    VerifyOrQuit(jr.Get<Mle::Mle>().IsRouter());

    SuccessOrQuit(comm.Get<MeshCoP::Commissioner>().Start(nullptr, CommissionerEventLog::HandleJoinerEvent, &eventLog));
    nexus.AdvanceTime(10 * Time::kOneSecondInMsec);
    VerifyOrQuit(comm.Get<MeshCoP::Commissioner>().IsActive());
    SuccessOrQuit(comm.Get<MeshCoP::Commissioner>().AddJoinerAny(kPskd, 120));
    comm.Get<MeshCoP::JoinerRouter>().SetJoinerUdpPort(kJoinerPort);
    jr.Get<MeshCoP::JoinerRouter>().SetJoinerUdpPort(kJoinerPort);
    nexus.AdvanceTime(2 * Time::kOneSecondInMsec);

    PreCookieCaptureBuf capturedHello = {{}, 0};

    {
        MeshCoP::Dtls::Transport dummyTransport(jr.GetInstance(), kNoLinkSecurity);
        MeshCoP::Dtls::Session   dummySession(dummyTransport);
        static const uint8_t     kDummyPsk[] = {1, 2, 3, 4};
        Ip6::SockAddr            dst(comm.Get<Mle::Mle>().GetMeshLocalRloc(), Tmf::kUdpPort);

        SuccessOrQuit(dummyTransport.SetPsk(kDummyPsk, sizeof(kDummyPsk)));
        SuccessOrQuit(dummyTransport.Open(CapturePreCookieHelloTx, &capturedHello));
        SuccessOrQuit(dummySession.Connect(dst));
        nexus.AdvanceTime(50);
        VerifyOrQuit(capturedHello.mLen > 0);
        dummyTransport.Close();
        nexus.AdvanceTime(2500);
    }

    Ip6::InterfaceIdentifier probeIid;
    memset(probeIid.mFields.m8, 0x22, sizeof(probeIid.mFields.m8));
    Ip6::Address commAloc;
    comm.Get<Mle::Mle>().ComposeCommissionerAloc(comm.Get<MeshCoP::Commissioner>().GetSessionId(), commAloc);

    // 1) Pre-cookie ClientHello, empty DTLS encapsulation, and 1-byte malformed payload relayed via TMF kUriRelayRx
    //    must not leave Tmf::SecureAgent active, emit OT_COMMISSIONER_JOINER_START/END, or leave an orphaned timer.
    static const uint8_t kMalformed[] = {0xff};
    SendRelayRxTmf(jr, commAloc, kJoinerPort, probeIid, jr.Get<Mle::Mle>().GetRloc16(), capturedHello.mBytes,
                   capturedHello.mLen);
    SendRelayRxTmf(jr, commAloc, kJoinerPort, probeIid, jr.Get<Mle::Mle>().GetRloc16(), kMalformed, 0);
    SendRelayRxTmf(jr, commAloc, kJoinerPort, probeIid, jr.Get<Mle::Mle>().GetRloc16(), kMalformed, sizeof(kMalformed));
    nexus.AdvanceTime(100);

    VerifyOrQuit(!comm.Get<Tmf::SecureAgent>().IsConnectionActive());
    VerifyOrQuit(eventLog.CountOf(OT_COMMISSIONER_JOINER_START) == 0);
    VerifyOrQuit(eventLog.CountOf(OT_COMMISSIONER_JOINER_END) == 0);

    // Advance well past kJoinerSessionTimeoutMillis (20s) to confirm no orphaned timer fires END.
    nexus.AdvanceTime(25 * Time::kOneSecondInMsec);
    VerifyOrQuit(eventLog.CountOf(OT_COMMISSIONER_JOINER_START) == 0);
    VerifyOrQuit(eventLog.CountOf(OT_COMMISSIONER_JOINER_END) == 0);

    // 2) Legitimate two-hop Joiner commissioning emits exactly one START -> CONNECTED -> FINALIZE -> END sequence.
    {
        uint8_t channel = comm.Get<Mac::Mac>().GetPanChannel();

        joiner.Get<ThreadNetif>().Up();
        SuccessOrQuit(joiner.Get<Mac::Mac>().SetPanChannel(channel));
        joiner.Get<Mac::Mac>().SetSupportedChannelMask(Mac::ChannelMask(1 << channel));
        joiner.AllowList(jr);
        SuccessOrQuit(joiner.Get<MeshCoP::Seeker>().SetUdpPort(kJoinerPort));
    }
    sJoinerDone   = false;
    sJoinerResult = OT_ERROR_PENDING;
    SuccessOrQuit(joiner.Get<MeshCoP::Joiner>().Start(kPskd, nullptr, nullptr, nullptr, nullptr, nullptr,
                                                      HandleJoinerComplete, nullptr));

    for (uint32_t i = 0; (i < 600) && !sJoinerDone; i++)
    {
        nexus.AdvanceTime(100);
    }
    VerifyOrQuit(sJoinerDone && sJoinerResult == OT_ERROR_NONE);

    // Allow final DTLS close / guard timer to flush so END is recorded.
    nexus.AdvanceTime(5 * Time::kOneSecondInMsec);

    VerifyOrQuit(eventLog.CountOf(OT_COMMISSIONER_JOINER_START) == 1);
    VerifyOrQuit(eventLog.CountOf(OT_COMMISSIONER_JOINER_CONNECTED) == 1);
    VerifyOrQuit(eventLog.CountOf(OT_COMMISSIONER_JOINER_FINALIZE) == 1);
    VerifyOrQuit(eventLog.CountOf(OT_COMMISSIONER_JOINER_END) == 1);

    int startIdx = -1, connIdx = -1, finIdx = -1, endIdx = -1;
    for (uint8_t i = 0; i < eventLog.mCount; i++)
    {
        switch (eventLog.mEvents[i])
        {
        case OT_COMMISSIONER_JOINER_START:
            startIdx = i;
            break;
        case OT_COMMISSIONER_JOINER_CONNECTED:
            connIdx = i;
            break;
        case OT_COMMISSIONER_JOINER_FINALIZE:
            finIdx = i;
            break;
        case OT_COMMISSIONER_JOINER_END:
            endIdx = i;
            break;
        default:
            break;
        }
    }
    VerifyOrQuit((0 <= startIdx) && (startIdx < connIdx) && (connIdx < finIdx) && (finIdx < endIdx));

    IgnoreError(comm.Get<MeshCoP::Commissioner>().Stop());
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestUnauthInfraIfAndCleanup();
    ot::Nexus::TestLegitAndTimedTwoHopCommissioning();
    ot::Nexus::TestSessionReuseAndTimeout();
    ot::Nexus::TestMultiSessionIsolation();
    ot::Nexus::TestCommissionerPreCookieJoinerLifecycle();
    printf("All tests passed\n");
    return 0;
}
