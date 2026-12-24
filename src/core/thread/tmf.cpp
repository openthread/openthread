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

Error Agent::SendMessageTo(OwnedPtr<Message> &&aMessage, const Ip6::Address &aDest)
{
    return Send(aMessage.PassOwnership(), aDest, /* aAllowMulticastLoop */ false, nullptr, nullptr);
}

Error Agent::SendMessageTo(OwnedPtr<Message> &&aMessage,
                           const Ip6::Address &aDest,
                           ResponseHandler     aHandler,
                           void               *aContext)
{
    return Send(aMessage.PassOwnership(), aDest, /* aAllowMulticastLoop */ false, aHandler, aContext);
}

Error Agent::SendMessageAllowMulticastLoop(OwnedPtr<Message> &&aMessage, const Ip6::Address &aDest)
{
    return Send(aMessage.PassOwnership(), aDest, /* aAllowMulticastLoop */ true, nullptr, nullptr);
}

Error Agent::SendMessageAllowMulticastLoop(OwnedPtr<Message> &&aMessage,
                                           const Ip6::Address &aDest,
                                           ResponseHandler     aHandler,
                                           void               *aContext)
{
    return Send(aMessage.PassOwnership(), aDest, /* aAllowMulticastLoop */ true, aHandler, aContext);
}

Error Agent::Send(OwnedPtr<Message> &&aMessage,
                  const Ip6::Address &aDest,
                  bool                aAllowMulticastLoop,
                  ResponseHandler     aHandler,
                  void               *aContext)
{
    Ip6::MessageInfo messageInfo;

    messageInfo.SetPeerAddr(aDest);
    messageInfo.SetMulticastLoop(aAllowMulticastLoop);

    return Send(aMessage.PassOwnership(), messageInfo, aHandler, aContext);
}

Error Agent::Send(OwnedPtr<Message> &&aMessage,
                  Ip6::MessageInfo   &aMessageInfo,
                  ResponseHandler     aHandler,
                  void               *aContext)
{
    const ot::Coap::TxParameters *txParameters = nullptr;

#if OPENTHREAD_FTD
    ot::Coap::TxParameters sleepyChildTxParameters;

    OT_ASSERT(aMessage != nullptr);

    if (DetermineSleepyChildTxParameters(*aMessage, aMessageInfo.GetPeerAddr(), sleepyChildTxParameters))
    {
        txParameters = &sleepyChildTxParameters;
    }
#endif

    aMessageInfo.SetPeerPort(kUdpPort);
    aMessageInfo.SetSockAddr(aMessageInfo.GetPeerAddr().IsLinkLocalUnicastOrMulticast()
                                 ? Get<ThreadNetif>().GetLinkLocalAddress()
                                 : Get<Mle::Mle>().GetMeshLocalRloc());

    return SendMessage(aMessage.PassOwnership(), aMessageInfo, txParameters, aHandler, aContext);
}

Error Agent::SendToLocator(OwnedPtr<Message> &&aMessage, uint16_t aLocator16, ResponseHandler aHandler, void *aContext)
{
    Ip6::MessageInfo messageInfo;

    Get<Mle::Mle>().ComposeRloc(aLocator16, messageInfo.GetPeerAddr());

    return Send(aMessage.PassOwnership(), messageInfo, aHandler, aContext);
}

Error Agent::SendMessageToRloc(OwnedPtr<Message> &&aMessage, uint16_t aRloc16)
{
    return SendToLocator(aMessage.PassOwnership(), aRloc16, nullptr, nullptr);
}

Error Agent::SendMessageToRloc(OwnedPtr<Message> &&aMessage, uint16_t aRloc16, ResponseHandler aHandler, void *aContext)
{
    return SendToLocator(aMessage.PassOwnership(), aRloc16, aHandler, aContext);
}

Error Agent::SendMessageToLeaderAloc(OwnedPtr<Message> &&aMessage)
{
    return SendToLocator(aMessage.PassOwnership(), Mle::Aloc16::ForLeader(), nullptr, nullptr);
}

Error Agent::SendMessageToLeaderAloc(OwnedPtr<Message> &&aMessage, ResponseHandler aHandler, void *aContext)
{
    return SendToLocator(aMessage.PassOwnership(), Mle::Aloc16::ForLeader(), aHandler, aContext);
}

#if OPENTHREAD_FTD

const Child *Agent::FindSleepyChild(const Ip6::Address &aDest) const
{
    const Child    *child = nullptr;
    const Neighbor *neighbor;

    VerifyOrExit(Get<Mle::Mle>().IsRouterOrLeader() && !aDest.IsMulticast());

    neighbor = Get<NeighborTable>().FindNeighbor(aDest, Neighbor::kInStateValidOrRestoring);
    VerifyOrExit((neighbor != nullptr) && Get<ChildTable>().Contains(*neighbor) && !neighbor->IsRxOnWhenIdle());

    child = static_cast<const Child *>(neighbor);

exit:
    return child;
}

bool Agent::DetermineSleepyChildTxParameters(const Message          &aMessage,
                                             const Ip6::Address     &aDest,
                                             ot::Coap::TxParameters &aTxParameters) const
{
    static constexpr uint8_t  kMaxRetransmitSed = 2;
    static constexpr uint32_t kAckTimeoutGuard  = 2; // in seconds

    const ot::Coap::TxParameters &defaults     = ot::Coap::TxParameters::GetDefault();
    const Child                  *child        = FindSleepyChild(aDest);
    bool                          didDetermine = false;
    bool                          isCslChild   = false;
    uint32_t                      timeout; // Worst-case time to reach the child, incl. guard (in msec)
    uint32_t                      sedAckTimeout;

    VerifyOrExit(child != nullptr);

#if OPENTHREAD_CONFIG_MAC_CSL_TRANSMITTER_ENABLE
    if (child->IsCslSynchronized())
    {
        // A CSL-synchronized child is reached within one CSL period.
        isCslChild = true;
        timeout    = Time::UsecToMsec(Mac::CslPeriodToUsec(child->GetCslPeriod()));
    }
    else
#endif
    {
        // The poll period of the child is unknown, its child timeout is the only known upper bound.
        timeout = Time::SecToMsec(Min(child->GetTimeout(), kMaxSleepyChildTimeout - kAckTimeoutGuard));
    }

    timeout += Time::SecToMsec(kAckTimeoutGuard);
    sedAckTimeout = timeout / ((1U << (kMaxRetransmitSed + 1)) - 1);

    aTxParameters = defaults;

    if (aMessage.ReadType() == ot::Coap::kTypeNonConfirmable)
    {
        // NON is sent once.
        aTxParameters.mAckRandomFactorNumerator   = 1;
        aTxParameters.mAckRandomFactorDenominator = 1;
        aTxParameters.mMaxRetransmit              = 0;
        aTxParameters.mAckTimeout                 = Max(timeout, defaults.CalculateMaxTransmitWait());
    }
    else if (isCslChild)
    {
        aTxParameters.mAckTimeout = Max(timeout, defaults.mAckTimeout);
    }
    else
    {
        // Use fewer, longer retransmissions when the child timeout exceeds the default wait.
        aTxParameters.mMaxRetransmit = kMaxRetransmitSed;
        aTxParameters.mAckTimeout    = sedAckTimeout;

        if (aTxParameters.CalculateMaxTransmitWait() <= defaults.CalculateMaxTransmitWait())
        {
            aTxParameters = defaults;
        }
    }

    didDetermine = true;

exit:
    return didDetermine;
}

void Agent::AbortRequestsToSleepyChild(const Child &aChild)
{
    ChildDestFilterContext context;

    VerifyOrExit(!aChild.IsRxOnWhenIdle());

    context.mAgent = this;
    context.mChild = &aChild;

    AbortRequestsTo(&IsDestinationOfChild, &context);

exit:
    return;
}

bool Agent::IsDestinationOfChild(void *aContext, const Ip6::Address &aDest)
{
    const ChildDestFilterContext *context = static_cast<const ChildDestFilterContext *>(aContext);

    return context->mAgent->IsDestinationOfChild(*context->mChild, aDest);
}

bool Agent::IsDestinationOfChild(const Child &aChild, const Ip6::Address &aDest) const
{
    // Mirrors the address matching in `NeighborTable::FindNeighbor()`
    // used by `FindSleepyChild()` when the request was sent.

    bool matches = false;

    VerifyOrExit(!aDest.IsMulticast());

    if (aDest.IsLinkLocalUnicast())
    {
        Mac::ExtAddress extAddress;

        extAddress.SetFromIid(aDest.GetIid());
        matches = (extAddress == aChild.GetExtAddress());
    }
    else if (Get<Mle::Mle>().IsRoutingLocator(aDest))
    {
        matches = (aDest.GetIid().GetLocator() == aChild.GetRloc16());
    }
    else
    {
        matches = aChild.HasIp6Address(aDest);
    }

exit:
    return matches;
}

#endif // OPENTHREAD_FTD

Error Agent::SendResponseWithStateTlv(const Msg &aRequest, uint8_t aState)
{
    Error             error   = kErrorNone;
    OwnedPtr<Message> message = AllocateAndInitPriorityResponseFor(aRequest.mMessage);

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
    EnableKekUpdate();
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
