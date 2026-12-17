/*
 *  Copyright (c) 2025, The OpenThread Authors.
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

#ifndef OT_NEXUS_PLATFORM_NEXUS_INFRA_IF_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_INFRA_IF_HPP_

#include "instance/instance.hpp"

namespace ot {
namespace Nexus {

class Node;

class InfraIf : public InstanceLocator
{
    friend class Core;

public:
    using LinkLayerAddress = BorderRouter::InfraIf::LinkLayerAddress;

    explicit InfraIf(Instance &aInstance);

    void AfterInit(void);
    void Reset(void);

    bool IsInitialized(void) const { return mIfIndex != 0; }

    bool HasAddress(const Ip6::Address &aAddress) const;
    void AddAddress(const Ip6::Address &aAddress);
    void RemoveAddress(const Ip6::Address &aAddress);
    void RemoveAllAddresses(void);

    const Ip6::Address *FindAddress(const char *aPrefix) const;
    const Ip6::Address *FindAddress(const Ip6::Prefix &aPrefix) const;
    const Ip6::Address &FindMatchingAddress(const char *aPrefix) const;

    const Ip6::Address              &GetLinkLocalAddress(void) const { return mAddresses[0]; }
    const Heap::Array<Ip6::Address> &GetAddresses(void) const { return mAddresses; }

    const Ip6::Address &SelectSourceAddress(const Ip6::Address &aDestination) const;

    void SendIcmp6Nd(const Ip6::Address &aDestAddress, const uint8_t *aBuffer, uint16_t aBufferLength);
    void SendRouterAdvertisement(const Ip6::Address &aDestination,
                                 const Ip6::Prefix  *aPioPrefix,
                                 const Ip6::Prefix  *aRioPrefix);
    void StartRouterAdvertisement(const Ip6::Prefix &aPioPrefix, const Ip6::Prefix *aRioPrefix = nullptr);
    void StopRouterAdvertisement(void);
    void SendIp6(const Ip6::Header &aHeader, OwnedPtr<Message> aMessagePtr);

    /**
     * Enqueues a raw IPv6 packet for transmission on the infrastructure interface.
     *
     * @param[in] aBytes   A pointer to the raw IPv6 packet bytes.
     * @param[in] aLength  The length of @p aBytes in bytes.
     *
     * @retval kErrorNone          Successfully enqueued the packet for transmission.
     * @retval kErrorInvalidState  The node is not powered on.
     * @retval kErrorInvalidArgs   @p aBytes is `nullptr`, @p aLength is smaller than `sizeof(Ip6::Header)`, or the
     *                             IPv6 version field is not `6`.
     * @retval kErrorNoBufs        Insufficient message buffers to allocate the packet.
     */
    Error SendRawIp6(const uint8_t *aBytes, uint16_t aLength);
    void  SendEchoRequest(const Ip6::Address &aSrcAddress,
                          const Ip6::Address &aDestAddress,
                          uint16_t            aIdentifier,
                          uint16_t            aPayloadSize,
                          uint8_t             aHopLimit = Ip6::kDefaultHopLimit);
    void  SendUdp(const Ip6::Address &aSrcAddress,
                  const Ip6::Address &aDestAddress,
                  uint16_t            aSourcePort,
                  uint16_t            aDestPort,
                  Message            &aPayload);

    void Receive(Message &aMessage);
    void GetLinkLayerAddress(LinkLayerAddress &aLinkLayerAddress) const;

    /**
     * Computes the deterministic locally administered link-layer address derived from @p aNodeId.
     *
     * @param[in]  aNodeId            The node ID.
     * @param[out] aLinkLayerAddress  A reference to populate with the derived link-layer address.
     */
    static void GetLinkLayerAddress(uint32_t aNodeId, LinkLayerAddress &aLinkLayerAddress);

    typedef void (*EchoReplyHandler)(void *aContext, const Ip6::Address &aSource, uint16_t aId, uint16_t aSequence);

    void SetEchoReplyHandler(EchoReplyHandler aHandler, void *aContext) { mEchoReplyCallback.Set(aHandler, aContext); }

    void SetDhcp6ListeningEnabled(bool aEnable);
    void SetIsDnsServer(bool aEnable) { mIsDnsServer = aEnable; }
    void SendDhcp6(Message &aMessage, const Ip6::Address &aDestAddress);

    typedef bool (*UdpHook)(Instance &aInstance, Message &aMessage, const Ip6::MessageInfo &aMessageInfo);
    void SetUdpHook(UdpHook aHook) { mUdpHook = aHook; }

    /**
     * Callback invoked when an infrastructure-interface IPv6 packet is not consumed by DHCPv6, ICMPv6 ND/Echo, mDNS,
     * TREL, Upstream DNS, platform UDP sockets, or `UdpHook`, before generic forwarding to `Ip6::Ip6::SendRaw()`.
     *
     * @param[in] aInstance  The receiving OpenThread instance.
     * @param[in] aMessage   The received raw IPv6 packet with its offset set to `0` (start of IPv6 header).
     * @param[in] aContext   Opaque user context registered with `SetIp6Hook()`.
     *
     * @retval TRUE   The packet was consumed and should not be forwarded to the OpenThread IPv6 stack.
     * @retval FALSE  The packet was not consumed and normal generic IPv6 forwarding should proceed.
     */
    using Ip6Hook = bool (*)(Instance &aInstance, Message &aMessage, void *aContext);

    /**
     * Sets or clears the raw IPv6 receive hook on this infrastructure interface.
     *
     * The hook is cleared automatically on `Reset()`.
     *
     * @param[in] aHook     The hook callback, or `nullptr` to disable.
     * @param[in] aContext  Opaque user context passed to @p aHook.
     */
    void SetIp6Hook(Ip6Hook aHook, void *aContext = nullptr) { mIp6Hook.Set(aHook, aContext); }

private:
    void EnqueueTxPacket(Message &aMessage);
    void ProcessIcmp6Nd(const Ip6::Address &aSrcAddress, const uint8_t *aBuffer, uint16_t aBufferLength);
    void SendPeriodicRouterAdvertisement(void);
    void HandlePrefixInfoOption(const Ip6::Nd::PrefixInfoOption &aPio);
    void HandleRouterSolicitation(const Ip6::Address &aSrcAddress);
    void HandleEchoRequest(const Ip6::Header &aHeader, Message &aMessage);
    void HandleEchoReply(const Ip6::Header &aHeader, Message &aMessage);

    void HandleRaTimer(void);

    MessageQueue mPendingTxQueue;

    uint32_t                   mIfIndex;
    Heap::Array<Ip6::Address>  mAddresses;
    Callback<EchoReplyHandler> mEchoReplyCallback;
    UdpHook                    mUdpHook;
    Callback<Ip6Hook>          mIp6Hook;

    Ip6::Prefix mPioPrefix;
    Ip6::Prefix mRioPrefix;
    bool        mHasRioPrefix;
    bool        mDhcp6PdListening;
    bool        mIsDnsServer;

    using RaTimer = TimerMilliIn<InfraIf, &InfraIf::HandleRaTimer>;

    RaTimer mRaTimer;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_INFRA_IF_HPP_
