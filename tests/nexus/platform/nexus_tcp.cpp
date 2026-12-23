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

#include "nexus_tcp.hpp"

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

#include <algorithm>
#include <utility>

#include "nexus_core.hpp"
#include "nexus_node.hpp"
#include "common/as_core_type.hpp"
#include "common/code_utils.hpp"
#include "common/num_utils.hpp"

namespace ot {
namespace Nexus {

//---------------------------------------------------------------------------------------------------------------------
// Tcp

Tcp::Tcp(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mNextEndpointId(1)
    , mMaxTxBufferSize(kDefaultMaxTxBufferSize)
    , mNextEphemeralPort(kEphemeralPortMin)
    , mRxPaused(false)
{
}

Tcp::~Tcp(void) { Reset(); }

void Tcp::Reset(void)
{
    struct PeerRef
    {
        uint32_t mNodeId;
        uint64_t mEndpointId;
    };

    Core                *core = Core::GetActive();
    std::vector<PeerRef> peersToReset;

    for (auto &pair : mEndpoints)
    {
        Endpoint &endpoint = *pair.second;

        if (core != nullptr)
        {
            CancelEndpointEvents(endpoint, core->GetScheduler());
        }

        if (endpoint.mPeerNodeId != kInvalidNodeId)
        {
            peersToReset.push_back(PeerRef{endpoint.mPeerNodeId, endpoint.mPeerEndpointId});
        }
    }

    mEndpoints.clear();
    mConnMap.clear();
    mListeners.clear();
    mMaxTxBufferSize   = kDefaultMaxTxBufferSize;
    mRxPaused          = false;
    mNextEphemeralPort = kEphemeralPortMin;

    if (core != nullptr)
    {
        for (const PeerRef &peerRef : peersToReset)
        {
            Node *peerNode = core->FindNodeById(peerRef.mNodeId);

            if ((peerNode != nullptr) && peerNode->IsPowered())
            {
                Endpoint *peerEndpoint = peerNode->mTcp.FindEndpoint(peerRef.mEndpointId);

                if (peerEndpoint != nullptr)
                {
                    peerEndpoint->mPeerNodeId     = kInvalidNodeId;
                    peerEndpoint->mPeerEndpointId = 0;
                    ScheduleDisconnect(*peerEndpoint, OT_PLAT_TCP_DISCONNECT_REASON_RESET);
                }
            }
        }
    }
}

bool Tcp::ListenersOverlap(const Ip6::PlatTcp::SockAddr &aFirst, const Ip6::PlatTcp::SockAddr &aSecond)
{
    bool overlaps = false;

    VerifyOrExit(aFirst.GetPort() == aSecond.GetPort());
    VerifyOrExit(aFirst.GetAddress().IsUnspecified() || aSecond.GetAddress().IsUnspecified() ||
                 (aFirst.GetAddress() == aSecond.GetAddress()));
    VerifyOrExit((aFirst.GetIfIndex() == 0) || (aSecond.GetIfIndex() == 0) ||
                 (aFirst.GetIfIndex() == aSecond.GetIfIndex()));

    overlaps = true;

exit:
    return overlaps;
}

void Tcp::CancelEvent(Scheduler &aScheduler, Scheduler::EventId &aEventId)
{
    VerifyOrExit(aEventId != Scheduler::kInvalidEventId);

    aScheduler.Cancel(aEventId);
    aEventId = Scheduler::kInvalidEventId;

exit:
    return;
}

void Tcp::CancelEndpointEvents(Endpoint &aEndpoint, Scheduler &aScheduler)
{
    CancelEvent(aScheduler, aEndpoint.mConnectEventId);
    CancelEvent(aScheduler, aEndpoint.mConnectedEventId);
    CancelEvent(aScheduler, aEndpoint.mTxReadyEventId);
    CancelEvent(aScheduler, aEndpoint.mRxEventId);
    CancelEvent(aScheduler, aEndpoint.mDisconnectEventId);
}

Error Tcp::EnableListener(otPlatTcpListener &aListener, const Ip6::PlatTcp::SockAddr &aLocalSockAddr)
{
    Error error = kErrorNone;

    VerifyOrExit(GetNode().IsPowered(), error = kErrorFailed);
    VerifyOrExit(aLocalSockAddr.GetPort() != 0, error = kErrorFailed);

    for (const ListenerEntry &entry : mListeners)
    {
        VerifyOrExit(entry.mListener != &aListener, error = kErrorAlready);
        VerifyOrExit(!ListenersOverlap(entry.mLocalSockAddr, aLocalSockAddr), error = kErrorAlready);
    }

    mListeners.push_back(ListenerEntry{&aListener, aLocalSockAddr});

exit:
    return error;
}

void Tcp::DisableListener(otPlatTcpListener &aListener)
{
    for (auto it = mListeners.begin(); it != mListeners.end(); ++it)
    {
        if (it->mListener == &aListener)
        {
            mListeners.erase(it);
            break;
        }
    }
}

otPlatTcpListener *Tcp::FindMatchingListener(const Ip6::PlatTcp::SockAddr &aDestSockAddr) const
{
    otPlatTcpListener *matched   = nullptr;
    uint8_t            bestScore = 0;

    for (const ListenerEntry &entry : mListeners)
    {
        uint8_t score = 1;

        if (entry.mLocalSockAddr.GetPort() != aDestSockAddr.GetPort())
        {
            continue;
        }

        if (!entry.mLocalSockAddr.GetAddress().IsUnspecified())
        {
            if (entry.mLocalSockAddr.GetAddress() != aDestSockAddr.GetAddress())
            {
                continue;
            }

            score += 2;
        }

        if ((entry.mLocalSockAddr.GetIfIndex() != 0) && (aDestSockAddr.GetIfIndex() != 0))
        {
            if (entry.mLocalSockAddr.GetIfIndex() != aDestSockAddr.GetIfIndex())
            {
                continue;
            }

            score += 1;
        }
        else if (entry.mLocalSockAddr.GetIfIndex() == aDestSockAddr.GetIfIndex())
        {
            score += 1;
        }

        if (score > bestScore)
        {
            bestScore = score;
            matched   = entry.mListener;
        }
    }

    return matched;
}

uint16_t Tcp::AllocateEphemeralPort(void)
{
    uint16_t port = mNextEphemeralPort;

    if (mNextEphemeralPort == kEphemeralPortMax)
    {
        mNextEphemeralPort = kEphemeralPortMin;
    }
    else
    {
        mNextEphemeralPort++;
    }

    return port;
}

void Tcp::SelectSourceAddress(const Ip6::Address &aPeerAddress, Ip6::Address &aOutAddress) const
{
    const Ip6::Address *srcAddr;

    aOutAddress.Clear();

    if (aPeerAddress.IsLoopback())
    {
        aOutAddress = aPeerAddress;
        ExitNow();
    }

    if (Core::Get().IsThreadAddress(aPeerAddress))
    {
        srcAddr = Get<Ip6::Ip6>().SelectSourceAddress(aPeerAddress);

        if (srcAddr != nullptr)
        {
            aOutAddress = *srcAddr;
            ExitNow();
        }
    }

    if (GetNode().mInfraIf.GetAddresses().GetLength() > 0)
    {
        aOutAddress = GetNode().mInfraIf.SelectSourceAddress(aPeerAddress);
        ExitNow();
    }

    srcAddr = Get<Ip6::Ip6>().SelectSourceAddress(aPeerAddress);

    if (srcAddr != nullptr)
    {
        aOutAddress = *srcAddr;
    }

exit:
    return;
}

Tcp::Endpoint &Tcp::CreateEndpoint(otPlatTcpConnection          &aConn,
                                   const Ip6::PlatTcp::SockAddr &aLocalSockAddr,
                                   const Ip6::PlatTcp::SockAddr &aPeerSockAddr)
{
    std::unique_ptr<Endpoint> endpoint(new Endpoint());
    Endpoint                 *endpointPtr = endpoint.get();
    uint64_t                  id          = mNextEndpointId++;

    VerifyOrQuit(mConnMap.find(&aConn) == mConnMap.end());

    endpoint->mOwner         = this;
    endpoint->mId            = id;
    endpoint->mConn          = &aConn;
    endpoint->mState         = kStateConnecting;
    endpoint->mLocalSockAddr = aLocalSockAddr;
    endpoint->mPeerSockAddr  = aPeerSockAddr;

    mEndpoints.emplace(id, std::move(endpoint));
    mConnMap.emplace(&aConn, id);

    return *endpointPtr;
}

Tcp::Endpoint *Tcp::FindEndpoint(uint64_t aEndpointId)
{
    auto it = mEndpoints.find(aEndpointId);

    return (it != mEndpoints.end()) ? it->second.get() : nullptr;
}

Tcp::Endpoint *Tcp::FindEndpoint(otPlatTcpConnection &aConn)
{
    Endpoint *endpoint = nullptr;
    auto      it       = mConnMap.find(&aConn);

    VerifyOrExit(it != mConnMap.end());
    endpoint = FindEndpoint(it->second);

exit:
    return endpoint;
}

Tcp::Endpoint *Tcp::FindPeerEndpoint(const Endpoint &aEndpoint, Node *&aOutPeerNode)
{
    Endpoint *peerEndpoint = nullptr;
    Core     *core         = Core::GetActive();

    aOutPeerNode = nullptr;

    VerifyOrExit((core != nullptr) && (aEndpoint.mPeerNodeId != kInvalidNodeId));

    aOutPeerNode = core->FindNodeById(aEndpoint.mPeerNodeId);
    VerifyOrExit((aOutPeerNode != nullptr) && aOutPeerNode->IsPowered());

    peerEndpoint = aOutPeerNode->mTcp.FindEndpoint(aEndpoint.mPeerEndpointId);

exit:
    if (peerEndpoint == nullptr)
    {
        aOutPeerNode = nullptr;
    }

    return peerEndpoint;
}

void Tcp::RemoveEndpoint(Endpoint &aEndpoint)
{
    Core                *core = Core::GetActive();
    uint64_t             id   = aEndpoint.mId;
    otPlatTcpConnection *conn = aEndpoint.mConn;

    if (core != nullptr)
    {
        CancelEndpointEvents(aEndpoint, core->GetScheduler());
    }

    mConnMap.erase(conn);
    mEndpoints.erase(id);
}

Error Tcp::Connect(otPlatTcpConnection          &aConn,
                   const Ip6::PlatTcp::SockAddr &aPeerSockAddr,
                   const Ip6::PlatTcp::SockAddr *aLocalSockAddr)
{
    Error                  error = kErrorNone;
    Ip6::PlatTcp::SockAddr localSockAddr;

    VerifyOrExit(GetNode().IsPowered(), error = kErrorFailed);
    VerifyOrExit(aPeerSockAddr.GetPort() != 0, error = kErrorFailed);
    VerifyOrExit(mConnMap.find(&aConn) == mConnMap.end(), error = kErrorFailed);

    if (aLocalSockAddr != nullptr)
    {
        localSockAddr = *aLocalSockAddr;
    }
    else
    {
        localSockAddr.Clear();
    }

    if (localSockAddr.GetIfIndex() == 0)
    {
        localSockAddr.SetIfIndex(aPeerSockAddr.GetIfIndex());
    }

    if (localSockAddr.GetPort() == 0)
    {
        localSockAddr.SetPort(AllocateEphemeralPort());
    }

    if (localSockAddr.GetAddress().IsUnspecified())
    {
        Ip6::Address srcAddr;

        SelectSourceAddress(aPeerSockAddr.GetAddress(), srcAddr);
        localSockAddr.SetAddress(srcAddr);
    }

    {
        Endpoint &endpoint = CreateEndpoint(aConn, localSockAddr, aPeerSockAddr);

        ScheduleConnect(endpoint);
    }

exit:
    return error;
}

void Tcp::NotifyTxPending(otPlatTcpConnection &aConn)
{
    Endpoint *endpoint = FindEndpoint(aConn);

    VerifyOrExit(GetNode().IsPowered() && (endpoint != nullptr));
    VerifyOrExit((endpoint->mState == kStateConnected) && !endpoint->mDisconnectScheduled);

    endpoint->mTxNotifyPending = true;

    if (endpoint->mTxBuffer.size() < mMaxTxBufferSize)
    {
        ScheduleTxReady(*endpoint);
    }

exit:
    return;
}

uint16_t Tcp::Send(otPlatTcpConnection &aConn, const uint8_t *aBuffer, uint16_t aLength)
{
    uint16_t  bytesCopied  = 0;
    Endpoint *endpoint     = FindEndpoint(aConn);
    Node     *peerNode     = nullptr;
    Endpoint *peerEndpoint = nullptr;
    size_t    available;

    VerifyOrExit(GetNode().IsPowered() && (endpoint != nullptr));
    VerifyOrExit((aBuffer != nullptr) && (aLength > 0));
    VerifyOrExit((endpoint->mState == kStateConnected) && !endpoint->mDisconnectScheduled);
    VerifyOrExit(endpoint->mTxBuffer.size() < mMaxTxBufferSize);

    peerEndpoint = FindPeerEndpoint(*endpoint, peerNode);
    VerifyOrExit(peerEndpoint != nullptr);

    available   = mMaxTxBufferSize - endpoint->mTxBuffer.size();
    bytesCopied = static_cast<uint16_t>(Min<size_t>(aLength, available));
    VerifyOrExit(bytesCopied > 0);

    endpoint->mTxBuffer.insert(endpoint->mTxBuffer.end(), aBuffer, aBuffer + bytesCopied);

    if (!peerNode->mTcp.IsRxPaused())
    {
        ScheduleRx(*peerEndpoint);
    }

exit:
    return bytesCopied;
}

void Tcp::Close(otPlatTcpConnection &aConn)
{
    Endpoint  *endpoint     = FindEndpoint(aConn);
    Node      *peerNode     = nullptr;
    Endpoint  *peerEndpoint = nullptr;
    Scheduler &scheduler    = Core::Get().GetScheduler();

    VerifyOrExit(GetNode().IsPowered() && (endpoint != nullptr));
    VerifyOrExit((endpoint->mState != kStateClosing) && !endpoint->mDisconnectScheduled);

    CancelEvent(scheduler, endpoint->mConnectEventId);
    CancelEvent(scheduler, endpoint->mConnectedEventId);
    CancelEvent(scheduler, endpoint->mTxReadyEventId);
    endpoint->mTxNotifyPending = false;
    endpoint->mState           = kStateClosing;

    peerEndpoint = FindPeerEndpoint(*endpoint, peerNode);

    if (!endpoint->mTxBuffer.empty() && (peerEndpoint != nullptr))
    {
        if (!peerNode->mTcp.IsRxPaused())
        {
            ScheduleRx(*peerEndpoint);
        }

        ExitNow();
    }

    if ((peerEndpoint != nullptr) && (peerEndpoint->mState == kStateClosing) && !peerEndpoint->mTxBuffer.empty())
    {
        if (!IsRxPaused())
        {
            ScheduleRx(*endpoint);
        }

        ExitNow();
    }

    ScheduleDisconnect(*endpoint, OT_PLAT_TCP_DISCONNECT_REASON_CLOSED);

    if (peerEndpoint != nullptr)
    {
        ScheduleDisconnect(*peerEndpoint, OT_PLAT_TCP_DISCONNECT_REASON_CLOSED);
    }

exit:
    return;
}

void Tcp::Abort(otPlatTcpConnection &aConn)
{
    Endpoint *endpoint     = FindEndpoint(aConn);
    Node     *peerNode     = nullptr;
    Endpoint *peerEndpoint = nullptr;

    VerifyOrExit(endpoint != nullptr);

    peerEndpoint = FindPeerEndpoint(*endpoint, peerNode);

    RemoveEndpoint(*endpoint);

    if (peerEndpoint != nullptr)
    {
        peerEndpoint->mPeerNodeId     = kInvalidNodeId;
        peerEndpoint->mPeerEndpointId = 0;

        if (Core::GetActive() != nullptr)
        {
            CancelEvent(Core::Get().GetScheduler(), peerEndpoint->mRxEventId);
            ScheduleDisconnect(*peerEndpoint, OT_PLAT_TCP_DISCONNECT_REASON_RESET);
        }
    }

exit:
    return;
}

void Tcp::SetMaxTxBufferSize(uint16_t aMaxSize)
{
    mMaxTxBufferSize = (aMaxSize > 0) ? aMaxSize : kDefaultMaxTxBufferSize;

    VerifyOrExit(GetNode().IsPowered());

    for (auto &pair : mEndpoints)
    {
        Endpoint &endpoint = *pair.second;

        if ((endpoint.mState == kStateConnected) && !endpoint.mDisconnectScheduled && endpoint.mTxNotifyPending &&
            (endpoint.mTxBuffer.size() < mMaxTxBufferSize))
        {
            ScheduleTxReady(endpoint);
        }
    }

exit:
    return;
}

void Tcp::SetRxPaused(bool aPaused)
{
    VerifyOrExit(mRxPaused != aPaused);

    mRxPaused = aPaused;

    VerifyOrExit(!mRxPaused && GetNode().IsPowered());

    for (auto &pair : mEndpoints)
    {
        Endpoint &endpoint = *pair.second;
        Node     *peerNode = nullptr;
        Endpoint *peerEndpoint;

        if ((endpoint.mState != kStateConnected) && (endpoint.mState != kStateClosing))
        {
            continue;
        }

        if (endpoint.mDisconnectScheduled)
        {
            continue;
        }

        peerEndpoint = FindPeerEndpoint(endpoint, peerNode);

        if ((peerEndpoint != nullptr) && !peerEndpoint->mTxBuffer.empty())
        {
            ScheduleRx(endpoint);
        }
    }

exit:
    return;
}

void Tcp::ScheduleConnect(Endpoint &aEndpoint)
{
    VerifyOrExit(aEndpoint.mConnectEventId == Scheduler::kInvalidEventId);

    aEndpoint.mConnectEventId =
        Core::Get().GetScheduler().ScheduleAt(Core::Get().GetNowMicro64(), HandleConnectEvent, &aEndpoint);

exit:
    return;
}

void Tcp::ScheduleConnected(Endpoint &aEndpoint)
{
    VerifyOrExit(aEndpoint.mConnectedEventId == Scheduler::kInvalidEventId);

    aEndpoint.mConnectedEventId =
        Core::Get().GetScheduler().ScheduleAt(Core::Get().GetNowMicro64(), HandleConnectedEvent, &aEndpoint);

exit:
    return;
}

void Tcp::ScheduleTxReady(Endpoint &aEndpoint)
{
    VerifyOrExit(aEndpoint.mTxReadyEventId == Scheduler::kInvalidEventId);

    aEndpoint.mTxReadyEventId =
        Core::Get().GetScheduler().ScheduleAt(Core::Get().GetNowMicro64(), HandleTxReadyEvent, &aEndpoint);

exit:
    return;
}

void Tcp::ScheduleRx(Endpoint &aEndpoint)
{
    VerifyOrExit(aEndpoint.mRxEventId == Scheduler::kInvalidEventId);

    aEndpoint.mRxEventId =
        Core::Get().GetScheduler().ScheduleAt(Core::Get().GetNowMicro64(), HandleRxEvent, &aEndpoint);

exit:
    return;
}

void Tcp::ScheduleDisconnect(Endpoint &aEndpoint, otPlatTcpDisconnectReason aReason)
{
    Scheduler &scheduler = Core::Get().GetScheduler();

    CancelEvent(scheduler, aEndpoint.mConnectEventId);
    CancelEvent(scheduler, aEndpoint.mConnectedEventId);
    CancelEvent(scheduler, aEndpoint.mTxReadyEventId);
    CancelEvent(scheduler, aEndpoint.mRxEventId);
    aEndpoint.mTxNotifyPending = false;

    if (!aEndpoint.mDisconnectScheduled)
    {
        aEndpoint.mDisconnectScheduled = true;
        aEndpoint.mDisconnectReason    = aReason;
        aEndpoint.mDisconnectEventId =
            scheduler.ScheduleAt(Core::Get().GetNowMicro64(), HandleDisconnectEvent, &aEndpoint);
    }
    else if (aReason == OT_PLAT_TCP_DISCONNECT_REASON_RESET)
    {
        aEndpoint.mDisconnectReason = aReason;
    }
}

void Tcp::HandleConnectEvent(void *aContext)
{
    Endpoint &endpoint = *static_cast<Endpoint *>(aContext);

    endpoint.mOwner->HandleConnectEvent(endpoint);
}

void Tcp::HandleConnectedEvent(void *aContext)
{
    Endpoint &endpoint = *static_cast<Endpoint *>(aContext);

    endpoint.mOwner->HandleConnectedEvent(endpoint);
}

void Tcp::HandleTxReadyEvent(void *aContext)
{
    Endpoint &endpoint = *static_cast<Endpoint *>(aContext);

    endpoint.mOwner->HandleTxReadyEvent(endpoint);
}

void Tcp::HandleRxEvent(void *aContext)
{
    Endpoint &endpoint = *static_cast<Endpoint *>(aContext);

    endpoint.mOwner->HandleRxEvent(endpoint);
}

void Tcp::HandleDisconnectEvent(void *aContext)
{
    Endpoint &endpoint = *static_cast<Endpoint *>(aContext);

    endpoint.mOwner->HandleDisconnectEvent(endpoint);
}

void Tcp::HandleConnectEvent(Endpoint &aEndpoint)
{
    uint32_t               clientNodeId     = GetNode().GetId();
    uint64_t               clientEndpointId = aEndpoint.mId;
    Ip6::PlatTcp::SockAddr localSockAddr    = aEndpoint.mLocalSockAddr;
    Ip6::PlatTcp::SockAddr destSockAddr     = aEndpoint.mPeerSockAddr;
    Node                  *targetNode       = nullptr;
    otPlatTcpListener     *listener         = nullptr;
    uint32_t               serverNodeId     = kInvalidNodeId;
    uint64_t               serverResetCount = 0;
    otPlatTcpConnection   *serverOtConn     = nullptr;

    aEndpoint.mConnectEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(GetNode().IsPowered() && (aEndpoint.mState == kStateConnecting) && !aEndpoint.mDisconnectScheduled);

    if (destSockAddr.GetIfIndex() == 0)
    {
        destSockAddr.SetIfIndex(localSockAddr.GetIfIndex());
    }

    if (destSockAddr.GetAddress().IsLoopback())
    {
        targetNode = &GetNode();
    }
    else if (!destSockAddr.GetAddress().IsUnspecified() && !destSockAddr.GetAddress().IsMulticast())
    {
        targetNode = Core::Get().FindNodeByAddress(destSockAddr.GetAddress());

        if ((targetNode != nullptr) && !targetNode->IsPowered())
        {
            targetNode = nullptr;

            for (Node &node : Core::Get().GetNodes())
            {
                if (node.IsPowered() && node.Matches(destSockAddr.GetAddress(), Node::kAnyNetifAddress))
                {
                    targetNode = &node;
                    break;
                }
            }
        }
    }

    if ((targetNode != nullptr) && targetNode->IsPowered())
    {
        listener = targetNode->mTcp.FindMatchingListener(destSockAddr);
    }

    if (listener == nullptr)
    {
        ScheduleDisconnect(aEndpoint, OT_PLAT_TCP_DISCONNECT_REASON_REFUSED);
        ExitNow();
    }

    serverNodeId     = targetNode->GetId();
    serverResetCount = targetNode->GetResetCount();

    // `otPlatTcpAccept()` may reentrantly disable the listener, abort/close the client, or power off a node;
    // re-lookup both endpoints afterward rather than holding pointers across the callback.
    UpdateActiveInstance(&targetNode->GetInstance());
    serverOtConn = otPlatTcpAccept(listener, &localSockAddr);

    {
        Node     *clientNode     = Core::Get().FindNodeById(clientNodeId);
        Endpoint *clientEndpoint = ((clientNode != nullptr) && clientNode->IsPowered())
                                       ? clientNode->mTcp.FindEndpoint(clientEndpointId)
                                       : nullptr;
        Node     *serverNode     = Core::Get().FindNodeById(serverNodeId);
        bool      serverAlive =
            (serverNode != nullptr) && serverNode->IsPowered() && (serverNode->GetResetCount() == serverResetCount);

        if ((serverOtConn == nullptr) || !serverAlive)
        {
            if ((clientEndpoint != nullptr) && (clientEndpoint->mState == kStateConnecting) &&
                !clientEndpoint->mDisconnectScheduled)
            {
                ScheduleDisconnect(*clientEndpoint, OT_PLAT_TCP_DISCONNECT_REASON_REFUSED);
            }

            ExitNow();
        }

        Endpoint &serverEndpoint = serverNode->mTcp.CreateEndpoint(*serverOtConn, destSockAddr, localSockAddr);

        if ((clientEndpoint == nullptr) || (clientEndpoint->mState != kStateConnecting) ||
            clientEndpoint->mDisconnectScheduled)
        {
            ScheduleDisconnect(serverEndpoint, OT_PLAT_TCP_DISCONNECT_REASON_RESET);
            ExitNow();
        }

        clientEndpoint->mState          = kStateConnectedPending;
        clientEndpoint->mPeerNodeId     = serverNodeId;
        clientEndpoint->mPeerEndpointId = serverEndpoint.mId;

        serverEndpoint.mState          = kStateConnectedPending;
        serverEndpoint.mPeerNodeId     = clientNodeId;
        serverEndpoint.mPeerEndpointId = clientEndpointId;

        ScheduleConnected(serverEndpoint);
        ScheduleConnected(*clientEndpoint);
    }

exit:
    return;
}

void Tcp::HandleConnectedEvent(Endpoint &aEndpoint)
{
    otPlatTcpConnection *conn = aEndpoint.mConn;
    Node                &node = GetNode();

    aEndpoint.mConnectedEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(node.IsPowered() && (aEndpoint.mState == kStateConnectedPending) && !aEndpoint.mDisconnectScheduled);

    aEndpoint.mState = kStateConnected;

    if (!mRxPaused)
    {
        Node     *peerNode     = nullptr;
        Endpoint *peerEndpoint = FindPeerEndpoint(aEndpoint, peerNode);

        if ((peerEndpoint != nullptr) && !peerEndpoint->mTxBuffer.empty())
        {
            ScheduleRx(aEndpoint);
        }
    }

    UpdateActiveInstance(&node.GetInstance());
    otPlatTcpHandleConnected(conn);

exit:
    return;
}

void Tcp::HandleTxReadyEvent(Endpoint &aEndpoint)
{
    otPlatTcpConnection *conn = aEndpoint.mConn;
    Node                &node = GetNode();

    aEndpoint.mTxReadyEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(node.IsPowered() && (aEndpoint.mState == kStateConnected) && !aEndpoint.mDisconnectScheduled);
    VerifyOrExit(aEndpoint.mTxNotifyPending && (aEndpoint.mTxBuffer.size() < mMaxTxBufferSize));

    aEndpoint.mTxNotifyPending = false;

    UpdateActiveInstance(&node.GetInstance());
    otPlatTcpHandleTxReady(conn);

exit:
    return;
}

void Tcp::HandleRxEvent(Endpoint &aEndpoint)
{
    uint8_t              buffer[kMaxRxChunkSize];
    uint16_t             chunkLen       = 0;
    otPlatTcpConnection *rxConn         = aEndpoint.mConn;
    Node                &rxNode         = GetNode();
    Node                *senderNode     = nullptr;
    Endpoint            *senderEndpoint = nullptr;

    aEndpoint.mRxEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(rxNode.IsPowered() && !mRxPaused);
    VerifyOrExit((aEndpoint.mState == kStateConnected) || (aEndpoint.mState == kStateClosing));
    VerifyOrExit(!aEndpoint.mDisconnectScheduled);

    senderEndpoint = FindPeerEndpoint(aEndpoint, senderNode);
    VerifyOrExit((senderEndpoint != nullptr) && !senderEndpoint->mTxBuffer.empty());

    chunkLen = static_cast<uint16_t>(Min<size_t>(senderEndpoint->mTxBuffer.size(), sizeof(buffer)));
    std::copy_n(senderEndpoint->mTxBuffer.begin(), chunkLen, buffer);
    senderEndpoint->mTxBuffer.erase(senderEndpoint->mTxBuffer.begin(), senderEndpoint->mTxBuffer.begin() + chunkLen);

    if ((senderEndpoint->mState == kStateConnected) && !senderEndpoint->mDisconnectScheduled &&
        senderEndpoint->mTxNotifyPending && (senderEndpoint->mTxBuffer.size() < senderNode->mTcp.mMaxTxBufferSize))
    {
        ScheduleTxReady(*senderEndpoint);
    }

    if (!senderEndpoint->mTxBuffer.empty())
    {
        ScheduleRx(aEndpoint);
    }
    else if (senderEndpoint->mState == kStateClosing)
    {
        if ((aEndpoint.mState != kStateClosing) || aEndpoint.mTxBuffer.empty())
        {
            ScheduleDisconnect(aEndpoint, OT_PLAT_TCP_DISCONNECT_REASON_CLOSED);
            ScheduleDisconnect(*senderEndpoint, OT_PLAT_TCP_DISCONNECT_REASON_CLOSED);
        }
        else if (!senderNode->mTcp.IsRxPaused())
        {
            ScheduleRx(*senderEndpoint);
        }
    }

    UpdateActiveInstance(&rxNode.GetInstance());
    otPlatTcpHandleReceive(rxConn, buffer, chunkLen);

exit:
    return;
}

void Tcp::HandleDisconnectEvent(Endpoint &aEndpoint)
{
    otPlatTcpConnection      *conn         = aEndpoint.mConn;
    otPlatTcpDisconnectReason reason       = aEndpoint.mDisconnectReason;
    Node                     &node         = GetNode();
    Node                     *peerNode     = nullptr;
    Endpoint                 *peerEndpoint = FindPeerEndpoint(aEndpoint, peerNode);

    aEndpoint.mDisconnectEventId = Scheduler::kInvalidEventId;

    if (peerEndpoint != nullptr)
    {
        peerEndpoint->mPeerNodeId     = kInvalidNodeId;
        peerEndpoint->mPeerEndpointId = 0;
    }

    // Forget the endpoint before invoking the callback so the caller can reentrantly reconnect the same handle.
    RemoveEndpoint(aEndpoint);

    VerifyOrExit(node.IsPowered());

    UpdateActiveInstance(&node.GetInstance());
    otPlatTcpHandleDisconnected(conn, reason);

exit:
    return;
}

Node &Tcp::GetNode(void) { return static_cast<Node &>(GetInstance()); }

const Node &Tcp::GetNode(void) const { return static_cast<const Node &>(GetInstance()); }

} // namespace Nexus
} // namespace ot

//---------------------------------------------------------------------------------------------------------------------
// otPlatTcp APIs

extern "C" {

otError otPlatTcpEnableListener(otPlatTcpListener *aListener, const otPlatTcpSockAddr *aLocalSockAddr)
{
    otError error = OT_ERROR_FAILED;

    VerifyOrExit((aListener != nullptr) && (aLocalSockAddr != nullptr));
    error = ot::Nexus::AsNode(otPlatTcpGetInstanceForListener(aListener))
                .mTcp.EnableListener(*aListener, ot::AsCoreType(aLocalSockAddr));

exit:
    return error;
}

void otPlatTcpDisableListener(otPlatTcpListener *aListener)
{
    VerifyOrExit(aListener != nullptr);
    ot::Nexus::AsNode(otPlatTcpGetInstanceForListener(aListener)).mTcp.DisableListener(*aListener);

exit:
    return;
}

otError otPlatTcpConnect(otPlatTcpConnection     *aConn,
                         const otPlatTcpSockAddr *aPeerSockAddr,
                         const otPlatTcpSockAddr *aLocalSockAddr)
{
    otError error = OT_ERROR_FAILED;

    VerifyOrExit((aConn != nullptr) && (aPeerSockAddr != nullptr));
    error = ot::Nexus::AsNode(otPlatTcpGetInstanceForConnection(aConn))
                .mTcp.Connect(*aConn, ot::AsCoreType(aPeerSockAddr), ot::AsCoreTypePtr(aLocalSockAddr));

exit:
    return error;
}

void otPlatTcpNotifyTxPending(otPlatTcpConnection *aConn)
{
    VerifyOrExit(aConn != nullptr);
    ot::Nexus::AsNode(otPlatTcpGetInstanceForConnection(aConn)).mTcp.NotifyTxPending(*aConn);

exit:
    return;
}

uint16_t otPlatTcpSend(otPlatTcpConnection *aConn, const uint8_t *aBuffer, uint16_t aLength)
{
    uint16_t sent = 0;

    VerifyOrExit(aConn != nullptr);
    sent = ot::Nexus::AsNode(otPlatTcpGetInstanceForConnection(aConn)).mTcp.Send(*aConn, aBuffer, aLength);

exit:
    return sent;
}

void otPlatTcpClose(otPlatTcpConnection *aConn)
{
    VerifyOrExit(aConn != nullptr);
    ot::Nexus::AsNode(otPlatTcpGetInstanceForConnection(aConn)).mTcp.Close(*aConn);

exit:
    return;
}

void otPlatTcpAbort(otPlatTcpConnection *aConn)
{
    VerifyOrExit(aConn != nullptr);
    ot::Nexus::AsNode(otPlatTcpGetInstanceForConnection(aConn)).mTcp.Abort(*aConn);

exit:
    return;
}

} // extern "C"

#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
