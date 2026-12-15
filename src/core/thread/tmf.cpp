/*
 *  Copyright (c) 2020, The OpenThread Authors.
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

/**
 * @file
 *   This file implements Thread Management Framework (TMF) functionalities.
 */

#include "thread/tmf.hpp"

#include "instance/instance.hpp"

namespace ot {
namespace Tmf {

//----------------------------------------------------------------------------------------------------------------------
// Agent

Agent::Agent(Instance &aInstance)
    : Coap::Coap(aInstance)
{
    SetInterceptor(&Filter, this);
    SetResourceHandler(&HandleResource);
}

Error Agent::Start(void) { return Coap::Start(kUdpPort, Ip6::kNetifThreadInternal); }

template <> void Agent::HandleTmf<kUriRelayRx>(Msg &aMsg)
{
    OT_UNUSED_VARIABLE(aMsg);

#if (OPENTHREAD_FTD && OPENTHREAD_CONFIG_COMMISSIONER_ENABLE)
    Get<MeshCoP::Commissioner>().HandleTmf<kUriRelayRx>(aMsg);
#endif
#if OPENTHREAD_CONFIG_BORDER_AGENT_ENABLE
    Get<MeshCoP::BorderAgent::Manager>().HandleTmf<kUriRelayRx>(aMsg);
#endif
}

bool Agent::HandleResource(CoapBase &aCoapBase, const char *aUriPath, Msg &aMsg)
{
    return static_cast<Agent &>(aCoapBase).HandleResource(aUriPath, aMsg);
}

bool Agent::HandleResource(const char *aUriPath, Msg &aMsg)
{
    bool didHandle = true;
    Uri  uri       = UriFromPath(aUriPath);

    if ((uri != kUriUnknown) && !aMsg.IsPostRequest())
    {
        IgnoreError(SendAckResponse(aMsg, ot::Coap::kCodeMethodNotAllowed));
        ExitNow();
    }

#define Case(kUri, Type)                   \
    case kUri:                             \
        Get<Type>().HandleTmf<kUri>(aMsg); \
        break

    switch (uri)
    {
        Case(kUriAddressError, AddressResolver);
        Case(kUriEnergyScan, EnergyScanServer);
        Case(kUriActiveGet, MeshCoP::ActiveDatasetManager);
        Case(kUriPendingGet, MeshCoP::PendingDatasetManager);
        Case(kUriPanIdQuery, PanIdQueryServer);

#if OPENTHREAD_FTD
        Case(kUriAddressQuery, AddressResolver);
        Case(kUriAddressNotify, AddressResolver);
        Case(kUriAddressSolicit, Mle::Mle);
        Case(kUriAddressRelease, Mle::Mle);
        Case(kUriActiveSet, MeshCoP::ActiveDatasetManager);
        Case(kUriActiveReplace, MeshCoP::ActiveDatasetManager);
        Case(kUriPendingSet, MeshCoP::PendingDatasetManager);
        Case(kUriLeaderPetition, MeshCoP::Leader);
        Case(kUriLeaderKeepAlive, MeshCoP::Leader);
        Case(kUriServerData, NetworkData::Leader);
        Case(kUriCommissionerGet, NetworkData::Leader);
        Case(kUriCommissionerSet, NetworkData::Leader);
        Case(kUriAnnounceBegin, AnnounceBeginServer);
        Case(kUriRelayTx, MeshCoP::JoinerRouter);
#endif

#if OPENTHREAD_CONFIG_JOINER_ENABLE
        Case(kUriJoinerEntrust, MeshCoP::Joiner);
#endif

#if OPENTHREAD_CONFIG_COMMISSIONER_ENABLE && OPENTHREAD_FTD
        Case(kUriPanIdConflict, MeshCoP::Commissioner);
        Case(kUriEnergyReport, MeshCoP::Commissioner);
        Case(kUriDatasetChanged, MeshCoP::Commissioner);
        // kUriRelayRx is handled below
#endif

#if OPENTHREAD_CONFIG_BORDER_AGENT_ENABLE || (OPENTHREAD_FTD && OPENTHREAD_CONFIG_COMMISSIONER_ENABLE)
        Case(kUriRelayRx, Agent);
#endif

#if OPENTHREAD_CONFIG_TMF_ANYCAST_LOCATOR_ENABLE
        Case(kUriAnycastLocate, AnycastLocator);
#endif

        Case(kUriDiagnosticGetRequest, NetDiag::Server);
        Case(kUriDiagnosticGetQuery, NetDiag::Server);
        Case(kUriDiagnosticReset, NetDiag::Server);

#if OPENTHREAD_CONFIG_TMF_NETDIAG_CLIENT_ENABLE
        Case(kUriDiagnosticGetAnswer, NetDiag::Client);
#endif

#if OPENTHREAD_CONFIG_HISTORY_TRACKER_ENABLE && OPENTHREAD_CONFIG_HISTORY_TRACKER_SERVER_ENABLE
        Case(kUriHistoryQuery, HistoryTracker::Server);
#endif
#if OPENTHREAD_CONFIG_HISTORY_TRACKER_ENABLE && OPENTHREAD_CONFIG_HISTORY_TRACKER_CLIENT_ENABLE
        Case(kUriHistoryAnswer, HistoryTracker::Client);
#endif

#if OPENTHREAD_FTD && OPENTHREAD_CONFIG_BACKBONE_ROUTER_ENABLE
#if OPENTHREAD_CONFIG_BACKBONE_ROUTER_MULTICAST_ROUTING_ENABLE
        Case(kUriMlr, BackboneRouter::Manager);
#endif
#endif
#if OPENTHREAD_CONFIG_BLE_TCAT_ENABLE
        Case(kUriTcatEnable, MeshCoP::TcatAgent);
#endif

    default:
        didHandle = false;
        break;
    }

#undef Case

exit:
    return didHandle;
}

Error Agent::Filter(void *aContext, const Msg &aRxMsg) { return static_cast<Agent *>(aContext)->Filter(aRxMsg); }

Error Agent::Filter(const Msg &aRxMsg) const
{
    Error error = kErrorNone;

    VerifyOrExit(IsTmfMessage(aRxMsg.mMessageInfo.GetPeerAddr(), aRxMsg.mMessageInfo.GetSockAddr(),
                              aRxMsg.mMessageInfo.GetSockPort()),
                 error = kErrorNotTmf);

    VerifyOrExit(aRxMsg.mMessage.IsLinkSecurityEnabled(), error = kErrorSecurity);

exit:
    return error;
}

bool Agent::IsTmfMessage(const Ip6::Address &aSourceAddress, const Ip6::Address &aDestAddress, uint16_t aDestPort) const
{
    bool isTmf = false;

    VerifyOrExit(aDestPort == kUdpPort);

    if (aSourceAddress.IsLinkLocalUnicast())
    {
        isTmf = aDestAddress.IsLinkLocalUnicastOrMulticast();
        ExitNow();
    }

    VerifyOrExit(Get<Mle::Mle>().IsMeshLocalAddress(aSourceAddress));
    VerifyOrExit(Get<Mle::Mle>().IsMeshLocalAddress(aDestAddress) || aDestAddress.IsLinkLocalMulticast() ||
                 aDestAddress.IsRealmLocalMulticast());

    isTmf = true;

exit:
    return isTmf;
}

Error Agent::SendMessageTo(Message &aMessage, const Ip6::Address &aDest)
{
    return SendMessageTo(aMessage, aDest, nullptr, nullptr);
}

Error Agent::SendMessageTo(OwnedPtr<Message> aMessage, const Ip6::Address &aDest)
{
    return Send(aMessage, aDest, /* aAllowMulticastLoop */ false, nullptr, nullptr);
}

Error Agent::SendMessageTo(Message &aMessage, const Ip6::Address &aDest, ResponseHandler aHandler, void *aContext)
{
    return Send(aMessage, aDest, /* aAllowMulticastLoop */ false, aHandler, aContext);
}

Error Agent::SendMessageTo(OwnedPtr<Message>   aMessage,
                           const Ip6::Address &aDest,
                           ResponseHandler     aHandler,
                           void               *aContext)
{
    return Send(aMessage, aDest, /* aAllowMulticastLoop */ false, aHandler, aContext);
}

Error Agent::SendMessageAllowMulticastLoop(Message &aMessage, const Ip6::Address &aDest)
{
    return SendMessageAllowMulticastLoop(aMessage, aDest, nullptr, nullptr);
}

Error Agent::SendMessageAllowMulticastLoop(OwnedPtr<Message> aMessage, const Ip6::Address &aDest)
{
    return Send(aMessage, aDest, /* aAllowMulticastLoop */ true, nullptr, nullptr);
}

Error Agent::SendMessageAllowMulticastLoop(Message            &aMessage,
                                           const Ip6::Address &aDest,
                                           ResponseHandler     aHandler,
                                           void               *aContext)
{
    return Send(aMessage, aDest, /* aAllowMulticastLoop */ true, aHandler, aContext);
}

Error Agent::SendMessageAllowMulticastLoop(OwnedPtr<Message>   aMessage,
                                           const Ip6::Address &aDest,
                                           ResponseHandler     aHandler,
                                           void               *aContext)
{
    return Send(aMessage, aDest, /* aAllowMulticastLoop */ true, aHandler, aContext);
}

Error Agent::Send(Message            &aMessage,
                  const Ip6::Address &aDest,
                  bool                aAllowMulticastLoop,
                  ResponseHandler     aHandler,
                  void               *aContext)
{
    Ip6::MessageInfo messageInfo;

    messageInfo.SetPeerAddr(aDest);
    PrepareMessageInfo(messageInfo);
    messageInfo.SetMulticastLoop(aAllowMulticastLoop);

    return SendMessage(aMessage, messageInfo, aHandler, aContext);
}

Error Agent::Send(OwnedPtr<Message>  &aMessage,
                  const Ip6::Address &aDest,
                  bool                aAllowMulticastLoop,
                  ResponseHandler     aHandler,
                  void               *aContext)
{
    Ip6::MessageInfo messageInfo;

    messageInfo.SetPeerAddr(aDest);
    messageInfo.SetMulticastLoop(aAllowMulticastLoop);

    return Send(aMessage, messageInfo, aHandler, aContext);
}

Error Agent::Send(OwnedPtr<Message> &aMessage, Ip6::MessageInfo &aMessageInfo, ResponseHandler aHandler, void *aContext)
{
    Error error;

    OT_ASSERT(aMessage != nullptr);

    PrepareMessageInfo(aMessageInfo);
    SuccessOrExit(error = SendMessage(*aMessage, aMessageInfo, aHandler, aContext));
    aMessage.Release();

exit:
    return error;
}

Error Agent::SendToLocator(OwnedPtr<Message> &aMessage, uint16_t aLocator16, ResponseHandler aHandler, void *aContext)
{
    Ip6::MessageInfo messageInfo;

    Get<Mle::Mle>().ComposeRloc(aLocator16, messageInfo.GetPeerAddr());

    return Send(aMessage, messageInfo, aHandler, aContext);
}

Error Agent::SendMessageToRloc(Message &aMessage, uint16_t aRloc16)
{
    return SendMessageToRloc(aMessage, aRloc16, nullptr, nullptr);
}

Error Agent::SendMessageToRloc(OwnedPtr<Message> aMessage, uint16_t aRloc16)
{
    return SendToLocator(aMessage, aRloc16, nullptr, nullptr);
}

Error Agent::SendMessageToRloc(Message &aMessage, uint16_t aRloc16, ResponseHandler aHandler, void *aContext)
{
    Ip6::MessageInfo messageInfo;

    Get<Mle::Mle>().ComposeRloc(aRloc16, messageInfo.GetPeerAddr());
    PrepareMessageInfo(messageInfo);

    return SendMessage(aMessage, messageInfo, aHandler, aContext);
}

Error Agent::SendMessageToRloc(OwnedPtr<Message> aMessage, uint16_t aRloc16, ResponseHandler aHandler, void *aContext)
{
    return SendToLocator(aMessage, aRloc16, aHandler, aContext);
}

Error Agent::SendMessageToLeaderAloc(Message &aMessage) { return SendMessageToLeaderAloc(aMessage, nullptr, nullptr); }

Error Agent::SendMessageToLeaderAloc(OwnedPtr<Message> aMessage)
{
    return SendToLocator(aMessage, Mle::Aloc16::ForLeader(), nullptr, nullptr);
}

Error Agent::SendMessageToLeaderAloc(Message &aMessage, ResponseHandler aHandler, void *aContext)
{
    Ip6::MessageInfo messageInfo;

    Get<Mle::Mle>().ComposeLeaderAloc(messageInfo.GetPeerAddr());
    PrepareMessageInfo(messageInfo);

    return SendMessage(aMessage, messageInfo, aHandler, aContext);
}

Error Agent::SendMessageToLeaderAloc(OwnedPtr<Message> aMessage, ResponseHandler aHandler, void *aContext)
{
    return SendToLocator(aMessage, Mle::Aloc16::ForLeader(), aHandler, aContext);
}

void Agent::PrepareMessageInfo(Ip6::MessageInfo &aMessageInfo) const
{
    // `GetPeerAddr()` must be already set.

    aMessageInfo.SetPeerPort(kUdpPort);
    aMessageInfo.SetSockAddr(aMessageInfo.GetPeerAddr().IsLinkLocalUnicastOrMulticast()
                                 ? Get<ThreadNetif>().GetLinkLocalAddress()
                                 : Get<Mle::Mle>().GetMeshLocalRloc());
}

Error Agent::SendResponseWithStateTlv(const Msg &aRequest, uint8_t aState)
{
    Error             error = kErrorNone;
    OwnedPtr<Message> message;

    message.Reset(AllocateAndInitPriorityResponseFor(aRequest.mMessage));
    VerifyOrExit(message != nullptr, error = kErrorNoBufs);

    SuccessOrExit(error = Tlv::Append<MeshCoP::StateTlv>(*message, aState));
    error = SendMessage(message.PassOwnership(), aRequest.mMessageInfo);

exit:
    return error;
}

uint8_t Agent::PriorityToDscp(Message::Priority aPriority)
{
    uint8_t dscp = Ip6::kDscpTmfNormalPriority;

    switch (aPriority)
    {
    case Message::kPriorityNet:
        dscp = Ip6::kDscpTmfNetPriority;
        break;

    case Message::kPriorityHigh:
    case Message::kPriorityNormal:
        break;

    case Message::kPriorityLow:
        dscp = Ip6::kDscpTmfLowPriority;
        break;
    }

    return dscp;
}

Message::Priority Agent::DscpToPriority(uint8_t aDscp)
{
    Message::Priority priority = Message::kPriorityNet;

    // If the sender does not use TMF specific DSCP value, we use
    // `kPriorityNet`. This ensures that senders that do not use the
    // new value (older firmware) experience the same behavior as
    // before where all TMF message were treated as `kPriorityNet`.

    switch (aDscp)
    {
    case Ip6::kDscpTmfNetPriority:
    default:
        break;
    case Ip6::kDscpTmfNormalPriority:
        priority = Message::kPriorityNormal;
        break;
    case Ip6::kDscpTmfLowPriority:
        priority = Message::kPriorityLow;
        break;
    }

    return priority;
}

#if OPENTHREAD_CONFIG_SECURE_TRANSPORT_ENABLE

SecureAgent::SecureAgent(Instance &aInstance)
    : Coap::Dtls::Transport(aInstance, kNoLinkSecurity)
    , Coap::SecureSession(aInstance, static_cast<Coap::Dtls::Transport &>(*this))
{
    SetAcceptCallback(&HandleDtlsAccept, this);

#if (OPENTHREAD_FTD && OPENTHREAD_CONFIG_COMMISSIONER_ENABLE) || OPENTHREAD_PLATFORM_NEXUS
    SetResourceHandler(&HandleResource);
#endif
}

MeshCoP::SecureSession *SecureAgent::HandleDtlsAccept(void *aContext, const Ip6::MessageInfo &aMessageInfo)
{
    OT_UNUSED_VARIABLE(aMessageInfo);

    return static_cast<SecureAgent *>(aContext)->HandleDtlsAccept();
}

Coap::SecureSession *SecureAgent::HandleDtlsAccept(void)
{
    return IsSessionInUse() ? nullptr : static_cast<Coap::SecureSession *>(this);
}

#if (OPENTHREAD_FTD && OPENTHREAD_CONFIG_COMMISSIONER_ENABLE) || OPENTHREAD_PLATFORM_NEXUS

bool SecureAgent::HandleResource(CoapBase &aCoapBase, const char *aUriPath, Msg &aMsg)
{
    return static_cast<SecureAgent &>(aCoapBase).HandleResource(aUriPath, aMsg);
}

bool SecureAgent::HandleResource(const char *aUriPath, Msg &aMsg)
{
    bool didHandle = false;
    Uri  uri       = UriFromPath(aUriPath);

#if (OPENTHREAD_FTD && OPENTHREAD_CONFIG_COMMISSIONER_ENABLE)
    if (uri == kUriJoinerFinalize)
    {
        Get<MeshCoP::Commissioner>().HandleTmf<kUriJoinerFinalize>(aMsg);
        didHandle = true;
    }
#endif

#if OPENTHREAD_PLATFORM_NEXUS
    if (mResourceHandler.IsSet())
    {
        didHandle = mResourceHandler.Invoke(uri, aMsg);
    }
#endif

    return didHandle;
}

#endif // (OPENTHREAD_FTD && OPENTHREAD_CONFIG_COMMISSIONER_ENABLE) || OPENTHREAD_PLATFORM_NEXUS

#endif // OPENTHREAD_CONFIG_SECURE_TRANSPORT_ENABLE

} // namespace Tmf
} // namespace ot
