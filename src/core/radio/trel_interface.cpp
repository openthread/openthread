/*
 *    Copyright (c) 2019, The OpenThread Authors.
 *    All rights reserved.
 *
 *    Redistribution and use in source and binary forms, with or without
 *    modification, are permitted provided that the following conditions are met:
 *    1. Redistributions of source code must retain the above copyright
 *       notice, this list of conditions and the following disclaimer.
 *    2. Redistributions in binary form must reproduce the above copyright
 *       notice, this list of conditions and the following disclaimer in the
 *       documentation and/or other materials provided with the distribution.
 *    3. Neither the name of the copyright holder nor the
 *       names of its contributors may be used to endorse or promote products
 *       derived from this software without specific prior written permission.
 *
 *    THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
 *    ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 *    WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 *    DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY
 *    DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 *    (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 *    LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 *    ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 *    (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 *    SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/**
 * @file
 *   This file implements Thread Radio Encapsulation Link (TREL) interface.
 */

#include "trel_interface.hpp"

#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE

#include "instance/instance.hpp"

namespace ot {
namespace Trel {

RegisterLogModule("TrelInterface");

Interface::Interface(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mUserEnabled(true)
    , mStackEnabled(false)
    , mFiltered(false)
    , mState(kStateUninitialized)
    , mUdpPort(0)
{
}

void Interface::Init(void)
{
    VerifyOrExit(mState == kStateUninitialized);
    mState = kStateDisabled;
    UpdateState();

exit:
    return;
}

void Interface::SetEnabled(bool aEnable, Requester aRequester)
{
    switch (aRequester)
    {
    case kRequesterUser:
        VerifyOrExit(mUserEnabled != aEnable);
        mUserEnabled = aEnable;
        LogInfo("User requested to %sable interface", aEnable ? "en" : "dis");
        break;

    case kRequesterStack:
        VerifyOrExit(mStackEnabled != aEnable);
        mStackEnabled = aEnable;
        break;
    }

    UpdateState();

exit:
    return;
}

void Interface::UpdateState(void)
{
    VerifyOrExit(mState != kStateUninitialized);

    if (mUserEnabled && mStackEnabled && otPlatTrelIsReady(&GetInstance()))
    {
        VerifyOrExit(mState == kStateDisabled);

        mState = kStateEnabled;

        otPlatTrelEnable(&GetInstance(), &mUdpPort);
        Get<PeerDiscoverer>().Start();

        LogInfo("Enabled interface, local port:%u", mUdpPort);
    }
    else
    {
        VerifyOrExit(mState == kStateEnabled);
        mState   = kStateDisabled;
        mUdpPort = 0;

        otPlatTrelDisable(&GetInstance());
        Get<PeerDiscoverer>().Stop();

        LogInfo("Disabled interface");
    }

exit:
    return;
}

const Counters *Interface::GetCounters(void) const { return otPlatTrelGetCounters(&GetInstance()); }

void Interface::ResetCounters(void) { otPlatTrelResetCounters(&GetInstance()); }

Error Interface::Send(Packet &aPacket, bool aIsDiscovery)
{
    Error error = kErrorNone;
    Peer *peerEntry;

    VerifyOrExit(IsEnabled(), error = kErrorAbort);

    switch (aPacket.GetHeader().GetType())
    {
    case Header::kTypeBroadcast:
        for (const Peer &peer : Get<PeerTable>())
        {
            uint32_t        originalPacketNumber = aPacket.GetHeader().GetPacketNumber();
            Header::AckMode originalAckMode      = aPacket.GetHeader().GetAckMode();
            Neighbor       *neighbor;

            if (!peer.HasValidSockAddr())
            {
                continue;
            }

            if (!aIsDiscovery && (peer.GetExtPanId() != Get<MeshCoP::NetworkIdentity>().GetExtPanId()))
            {
                continue;
            }

            neighbor = Get<NeighborTable>().FindNeighbor(peer.GetExtAddress(), Neighbor::kInStateAnyExceptInvalid);

            if (neighbor != nullptr)
            {
                aPacket.GetHeader().SetAckMode(Header::kAckRequested);
                aPacket.GetHeader().SetPacketNumber(neighbor->mTrelTxPacketNumber++);
                neighbor->mTrelCurrentPendingAcks++;
            }

            PlatSend(aPacket, peer.GetSockAddr());

            aPacket.GetHeader().SetPacketNumber(originalPacketNumber);
            aPacket.GetHeader().SetAckMode(originalAckMode);
        }
        break;

    case Header::kTypeUnicast:
    case Header::kTypeAck:
        peerEntry = Get<PeerTable>().FindMatching(aPacket.GetHeader().GetDestination());
        VerifyOrExit(peerEntry != nullptr, error = kErrorAbort);
        VerifyOrExit(peerEntry->HasValidSockAddr(), error = kErrorAbort);
        peerEntry->UpdateLastInteractionTime();
        PlatSend(aPacket, peerEntry->GetSockAddr());
        break;
    }

exit:
    return error;
}

void Interface::PlatSend(const Packet &aPacket, const Ip6::SockAddr &aDestAddr)
{
    VerifyOrExit(!mFiltered);
    otPlatTrelSend(&GetInstance(), aPacket.GetBuffer(), aPacket.GetLength(), &aDestAddr);

exit:
    return;
}

extern "C" void otPlatTrelHandleReadinessChanged(otInstance *aInstance)
{
    AsCoreType(aInstance).Get<Interface>().HandleReadinessChanged();
}

extern "C" void otPlatTrelHandleReceived(otInstance       *aInstance,
                                         uint8_t          *aBuffer,
                                         uint16_t          aLength,
                                         const otSockAddr *aSenderAddress)
{
    AsCoreType(aInstance).Get<Interface>().HandleReceived(aBuffer, aLength, AsCoreType(aSenderAddress));
}

void Interface::HandleReceived(uint8_t *aBuffer, uint16_t aLength, const Ip6::SockAddr &aSenderAddr)
{
    LogDebg("HandleReceived(aLength:%u)", aLength);

    VerifyOrExit(IsEnabled() && !mFiltered);

    mRxPacket.Init(aBuffer, aLength);
    Get<Link>().ProcessReceivedPacket(mRxPacket, aSenderAddr);

exit:
    return;
}

} // namespace Trel
} // namespace ot

OT_TOOL_WEAK bool otPlatTrelIsReady(otInstance *aInstance)
{
    OT_UNUSED_VARIABLE(aInstance);

    return true;
}

#endif // #if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
