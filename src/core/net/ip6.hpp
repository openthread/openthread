/*
 *  Copyright (c) 2016, The OpenThread Authors.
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
 *   This file includes definitions for IPv6 packet processing.
 */

#ifndef OT_CORE_NET_IP6_HPP_
#define OT_CORE_NET_IP6_HPP_

#include "openthread-core-config.h"

#include <stddef.h>

#include <openthread/ip6.h>
#include <openthread/nat64.h>
#include <openthread/udp.h>

#include "common/callback.hpp"
#include "common/encoding.hpp"
#include "common/frame_data.hpp"
#include "common/locator.hpp"
#include "common/log.hpp"
#include "common/message.hpp"
#include "common/message_allocator.hpp"
#include "common/non_copyable.hpp"
#include "common/owned_ptr.hpp"
#include "common/time_ticker.hpp"
#include "common/timer.hpp"
#include "net/checksum.hpp"
#include "net/icmp6.hpp"
#include "net/ip6_address.hpp"
#include "net/ip6_headers.hpp"
#include "net/ip6_mpl.hpp"
#include "net/ip6_types.hpp"
#include "net/netif.hpp"
#include "net/socket.hpp"
#include "net/tcp6.hpp"
#include "net/udp6.hpp"

namespace ot {

/**
 * @namespace ot::Ip6
 *
 * @brief
 *   This namespace includes definitions for IPv6 networking.
 */
namespace Ip6 {

/**
 * @addtogroup core-ipv6
 *
 * @brief
 *   This module includes definitions for the IPv6 network layer.
 *
 * @{
 *
 * @defgroup core-ip6-icmp6 ICMPv6
 * @defgroup core-ip6-ip6 IPv6
 * @defgroup core-ip6-mpl MPL
 * @defgroup core-ip6-netif Network Interfaces
 * @defgroup core-ip6-slaac SLAAC
 * @defgroup core-tcp TCP
 * @defgroup core-tcp-ext TCP Extension
 * @defgroup core-udp UDP
 *
 * @}
 */

/**
 * @addtogroup core-ip6-ip6
 *
 * @brief
 *   This module includes definitions for core IPv6 networking.
 *
 * @{
 */

/**
 * Implements the core IPv6 message processing.
 */
class Ip6 : public InstanceLocator, public MessageAllocator<Ip6, ReservedHeaderSize::kIp6Message>, private NonCopyable
{
    friend class ot::Instance;
    friend class ot::TimeTicker;
    friend class Mpl;

public:
    typedef otIp6ReceiveCallback ReceiveCallback; ///< IPv6 receive callback function pointer.

    /**
     * Initializes the object.
     *
     * @param[in]  aInstance   A reference to the otInstance object.
     */
    explicit Ip6(Instance &aInstance);

    /**
     * Allocates a new message buffer from the buffer pool and writes the IPv6 datagram to the message.
     *
     * The message priority is always determined from IPv6 message itself (@p aData) and the priority included in
     * @p aSettings is ignored.
     *
     * @param[in]  aData        A pointer to the IPv6 datagram buffer.
     * @param[in]  aDataLength  The size of the IPv6 datagram buffer pointed by @p aData.
     * @param[in]  aSettings    The message settings.
     *
     * @returns An `OwnedPtr<Message>` to the newly allocated message, or null if @p aData is null or malformed, or
     *          insufficient message buffers are available.
     */
    [[nodiscard]] OwnedPtr<Message> NewMessageFromData(const uint8_t           *aData,
                                                       uint16_t                 aDataLength,
                                                       const Message::Settings &aSettings);

    /**
     * Converts the IPv6 DSCP value to message priority level.
     *
     * @param[in]  aDscp  The IPv6 DSCP value.
     *
     * @returns The message priority level.
     */
    static Message::Priority DscpToPriority(uint8_t aDscp);

    /**
     * Sends an IPv6 datagram.
     *
     * @param[in]  aMessage      A reference to the message.
     * @param[in]  aMessageInfo  A reference to the message info associated with @p aMessage.
     * @param[in]  aIpProto      The Internet Protocol value.
     *
     * @retval kErrorNone     Successfully enqueued the message into an output interface.
     * @retval kErrorNoBufs   Insufficient available buffer to add the IPv6 headers.
     * @retval kErrorDrop     The message is a disallowed ICMPv6 message, an mDNS message, or a TMF message from an
     *                        untrusted origin and was not sent.
     */
    Error SendDatagram(Message &aMessage, MessageInfo &aMessageInfo, uint8_t aIpProto);

    /**
     * Sends an IPv6 datagram.
     *
     * This flavor of `SendDatagram()` accepts an `OwnedPtr<Message>` rvalue reference and always takes ownership of
     * the passed-in message (freeing it on error).
     *
     * @param[in]  aMessage      An `OwnedPtr` rvalue reference to the message to send (always takes ownership).
     * @param[in]  aMessageInfo  A reference to the message info associated with @p aMessage.
     * @param[in]  aIpProto      The Internet Protocol value.
     *
     * @retval kErrorNone     Successfully enqueued the message into an output interface.
     * @retval kErrorNoBufs   Insufficient available buffer to add the IPv6 headers.
     * @retval kErrorDrop     The message is a disallowed ICMPv6 message, an mDNS message, or a TMF message from an
     *                        untrusted origin and was not sent.
     */
    Error SendDatagram(OwnedPtr<Message> &&aMessage, MessageInfo &aMessageInfo, uint8_t aIpProto);

    /**
     * Sends a raw IPv6 datagram with a fully formed IPv6 header.
     *
     * @param[in]  aMessagePtr   An `OwnedPtr` rvalue reference to a message (always takes ownership).
     *
     * @retval kErrorNone          Successfully processed the message.
     * @retval kErrorDrop          Message was well-formed but not fully processed due to packet processing rules.
     * @retval kErrorInvalidArgs   The message has invalid origin (`kOriginThreadNetif`).
     * @retval kErrorNoBufs        Could not allocate necessary message buffers when processing the datagram.
     * @retval kErrorNoRoute       No route to host.
     * @retval kErrorParse         Encountered a malformed header when processing the message.
     */
    Error SendRaw(OwnedPtr<Message> &&aMessagePtr);

    /**
     * Processes a received IPv6 datagram.
     *
     * @param[in]  aMessagePtr       An `OwnedPtr` rvalue reference to a message (always takes ownership).
     * @param[in]  aIsReassembled    Indicates whether the datagram was reassembled from IPv6 fragments.
     * @param[in]  aRecursionDepth   The IP-in-IP encapsulation recursion depth.
     *
     * @retval kErrorNone     Successfully processed the message.
     * @retval kErrorDrop     Message was well-formed but not fully processed due to packet processing rules.
     * @retval kErrorNoBufs   Could not allocate necessary message buffers when processing the datagram.
     * @retval kErrorNoRoute  No route to host.
     * @retval kErrorParse    Encountered a malformed header when processing the message.
     */
    Error HandleDatagram(OwnedPtr<Message> &&aMessagePtr, bool aIsReassembled = false, uint8_t aRecursionDepth = 0);

    /**
     * Sets the callback to provide received raw IPv6 datagrams.
     *
     * By default, this callback does not pass Thread control traffic. See `SetReceiveIp6FilterEnabled()` to change
     * the Thread control traffic filter setting.
     *
     * @param[in]  aCallback    The receive callback function. Can be `nullptr` to disable the callback.
     * @param[in]  aContext     A pointer to application-specific context.
     */
    void SetReceiveCallback(ReceiveCallback aCallback, void *aContext) { mReceiveCallback.Set(aCallback, aContext); }

#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
    typedef otNat64ReceiveIp4Callback Ip4ReceiveCallback; ///< NAT64 IPv4 receive callback function pointer.

    /**
     * Sets the callback to provide received translated IPv4 datagrams.
     *
     * @param[in]  aCallback  The NAT64 IPv4 callbac, used when translated IPv4 datagram is received.
     * @param[in]  aContext   A pointer to application-specific context.
     */
    void SetNat64ReceiveIp4Callback(Ip4ReceiveCallback aCallback, void *aContext)
    {
        mIp4ReceiveCallback.Set(aCallback, aContext);
    }
#endif

    /**
     * Indicates whether or not Thread control traffic is filtered out when delivering IPv6 datagrams
     * via the callback specified in `SetReceiveIp6Callback()`.
     *
     * @returns  TRUE if Thread control traffic is filtered out, FALSE otherwise.
     */
    bool IsReceiveIp6FilterEnabled(void) const { return mReceiveFilterEnabled; }

    /**
     * Sets whether or not Thread control traffic is filtered out when delivering IPv6 datagrams
     * via the callback specified in `SetReceiveIp6Callback()`.
     *
     * @param[in]  aEnabled  TRUE if Thread control traffic is filtered out, FALSE otherwise.
     */
    void SetReceiveIp6FilterEnabled(bool aEnabled) { mReceiveFilterEnabled = aEnabled; }

    /**
     * Performs default source address selection.
     *
     * @param[in,out]  aMessageInfo  A reference to the message information.
     *
     * @retval  kErrorNone      Found a source address and updated SockAddr of @p aMessageInfo.
     * @retval  kErrorNotFound  No source address was found and @p aMessageInfo is unchanged.
     */
    Error SelectSourceAddress(MessageInfo &aMessageInfo) const;

    /**
     * Performs default source address selection.
     *
     * @param[in]  aDestination  The destination address.
     *
     * @returns A pointer to the selected IPv6 source address or `nullptr` if no source address was found.
     */
    const Address *SelectSourceAddress(const Address &aDestination) const;

    /**
     * Retrieves information about the IPv6 send queue.
     *
     * @param[out] aQueueInfo     A `PriorityQueue::Info` to populate with info about the send queue.
     */
    void GetSendQueueInfo(PriorityQueue::Info &aQueueInfo) const { mSendQueue.GetInfo(aQueueInfo); }

    /**
     * Converts an IP protocol number to a string.
     *
     * @param[in] aIpProto  An IP protocol number.
     *
     * @returns The string representation of @p aIpProto.
     */
    static const char *IpProtoToString(uint8_t aIpProto);

    /**
     * Converts an IP header ECN value to a string.
     *
     * @param[in] aEcn   The 2-bit ECN value.
     *
     * @returns The string representation of @p aEcn.
     */
    static const char *EcnToString(Ecn aEcn);

    /**
     * Indicates whether the address is on the thread link or not.
     *
     * @returns TRUE if the address is on the thread link, FALSE otherwise.
     */
    bool IsOnLink(const Address &aAddress) const;

    /**
     * Indicates whether a given IPv6 message contains an MPL Option in its Hop-by-Hop Options header.
     *
     * @param[in] aMessage  The IPv6 message to check.
     * @param[in] aHeader   The parsed IPv6 header of @p aMessage.
     *
     * @retval TRUE   The message contains an MPL Option in its Hop-by-Hop Options header.
     * @retval FALSE  The message does not contain an MPL Option in its Hop-by-Hop Options header.
     */
    bool HasMplOption(const Message &aMessage, const Header &aHeader) const;

#if OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE

    typedef otBorderRoutingCounters BrCounters; ///< Border Routing counters.

    /**
     * Returns a reference to the Border Routing counters.
     *
     * @returns A reference to the Border Routing counters.
     */
    const BrCounters &GetBorderRoutingCounters(void) const { return mBrCounters; }

    /**
     * Returns a reference to the Border Routing counters.
     *
     * @returns A reference to the Border Routing counters.
     */
    BrCounters &GetBorderRoutingCounters(void) { return mBrCounters; }

    /**
     * Resets the Border Routing counters.
     */
    void ResetBorderRoutingCounters(void) { ClearAllBytes(mBrCounters); }

#endif // OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE

#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE

    /**
     * Enables or disables the filter that drops TMF UDP messages from untrusted origin.
     *
     * @param[in]  aEnabled  TRUE to enable filter, FALSE otherwise.
     */
    void SetTmfOriginFilterEnabled(bool aEnabled) { mTmfOriginFilterEnabled = aEnabled; }

    /**
     * Indicates whether the filter that drops TMF UDP messages from untrusted origin is enabled or not.
     *
     * @returns TRUE if the filter is enabled, FALSE otherwise.
     */
    bool IsTmfOriginFilterEnabled(void) const { return mTmfOriginFilterEnabled; }

#endif

#if OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE

    /**
     * Callback invoked on an inbound Thread-netif IPv6 datagram at the entry of `HandleDatagram()`.
     *
     * The callback is invoked only for top-level, non-reassembled Thread-netif datagrams (it is not re-invoked on
     * IPv6 reassembly or decapsulated inner IP-in-IP tunnels), with @p aMessage offset set to zero. It may inspect or
     * mutate @p aMessage in place. Returning `kErrorDrop` (or any error other than `kErrorNone`) stops processing and
     * causes `HandleDatagram()` to drop the datagram.
     *
     * @param[in,out] aMessage  A reference to the received IPv6 datagram message.
     * @param[in]     aContext  A pointer to arbitrary context information.
     *
     * @retval kErrorNone  Continue normal processing of @p aMessage in `HandleDatagram()`.
     * @retval kErrorDrop  Drop @p aMessage without further processing.
     */
    typedef Error (*ThreadNetifRxHook)(Message &aMessage, void *aContext);

    /**
     * Sets or clears the testing hook for inbound Thread-netif IPv6 datagrams.
     *
     * This is intended for testing only and using it will make a device non-compliant with the Thread Specification.
     *
     * @param[in] aHook     The hook callback function, or `nullptr` to disable.
     * @param[in] aContext  A pointer to arbitrary context information passed to @p aHook.
     */
    void SetThreadNetifRxHook(ThreadNetifRxHook aHook, void *aContext) { mThreadNetifRxHook.Set(aHook, aContext); }

    /**
     * Processes a received IPv6 datagram without invoking `ThreadNetifRxHook`.
     *
     * This is intended for testing only (for example, re-injecting a previously intercepted datagram).
     *
     * @param[in] aMessagePtr  An `OwnedPtr` rvalue reference to a message (always takes ownership).
     *
     * @retval kErrorNone     Successfully processed the message.
     * @retval kErrorDrop     Message was well-formed but not fully processed due to packet processing rules.
     * @retval kErrorNoBufs   Could not allocate necessary message buffers when processing the datagram.
     * @retval kErrorNoRoute  No route to host.
     * @retval kErrorParse    Encountered a malformed header when processing the message.
     */
    Error HandleDatagramWithoutRxHook(OwnedPtr<Message> &&aMessagePtr);

#endif // OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE

private:
    static constexpr uint8_t kMaxRecursionDepth = 4;
    static constexpr uint8_t kReassemblyTimeout = OPENTHREAD_CONFIG_IP6_REASSEMBLY_TIMEOUT;

    static constexpr uint16_t kMinimalMtu = 1280;

    enum MessageOwnership : uint8_t
    {
        kTakeMessageCustody,
        kCopyMessageToUse,
    };

    static uint8_t                         PriorityToDscp(Message::Priority aPriority);
    [[nodiscard]] static OwnedPtr<Message> TakeOrCopyMessagePtr(OwnedPtr<Message> &aMessagePtr,
                                                                MessageOwnership   aMessageOwnership);

    void  EnqueueDatagram(Message &aMessage);
    void  HandleSendQueue(void);
    void  DetermineAction(const Message &aMessage,
                          const Header  &aHeader,
                          bool          &aForwardThread,
                          bool          &aForwardHost,
                          bool          &aReceive) const;
    Error PassToHost(OwnedPtr<Message> &aMessagePtr,
                     const Header      &aHeader,
                     uint8_t            aIpProto,
                     bool               aReceive,
                     MessageOwnership   aMessageOwnership);
    Error HandleExtensionHeaders(OwnedPtr<Message> &aMessagePtr,
                                 const Header      &aHeader,
                                 uint8_t           &aNextHeader,
                                 bool              &aReceive,
                                 bool              &aForwardHost);
    Error ResolveUpperLayerProtocol(const Message &aMessage, uint8_t &aNextHeader, OffsetRange &aOffsetRange) const;
    bool  HasIp6InIpTunnel(const Message &aMessage, uint8_t aNextHeader) const;
    Error ApplyUpperLayerFilters(const Message &aMessage, uint8_t aNextHeader) const;
#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    Error HandleFragment(Message &aMessage, const FragmentHeader &aFragmentHeader);
    Error FragmentDatagram(Message &aMessage, uint8_t aIpProto);
    void  CleanupFragmentationBuffer(void);
    void  HandleTimeTick(void);
    void  UpdateReassemblyList(void);
    void  SendIcmpError(Message &aMessage, Icmp6Header::Type aIcmpType, Icmp6Header::Code aIcmpCode);
#endif
    Error ReadHopByHopHeader(const Message &aMessage, OffsetRange &aOffsetRange, HopByHopHeader &aHbhHeader) const;
    Error AddMplOption(Message &aMessage, Header &aHeader);
    Error PrepareMulticastToLargerThanRealmLocal(Message &aMessage, const Header &aHeader);
    Error InsertMplOption(Message &aMessage, const Header &aHeader);
    Error RemoveMplOption(Message &aMessage);
    Error HandleOptions(Message &aMessage, const Header &aHeader, bool &aReceive, bool aIsHopByHop);
    Error Receive(Header            &aIp6Header,
                  OwnedPtr<Message> &aMessagePtr,
                  uint8_t            aIpProto,
                  MessageOwnership   aMessageOwnership);
#if OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE
    void UpdateBorderRoutingCounters(const Header &aHeader, uint16_t aMessageLength, bool aIsInbound);
#endif
#if OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE
    Error HandleDatagram(OwnedPtr<Message> &&aMessagePtr,
                         bool                aIsReassembled,
                         uint8_t             aRecursionDepth,
                         bool                aAllowRxHook);
#endif

    static constexpr uint8_t kAllowedIcmpTypes[] = {
        Icmp6Header::kTypeDstUnreach,       Icmp6Header::kTypePacketToBig, Icmp6Header::kTypeTimeExceeded,
        Icmp6Header::kTypeParameterProblem, Icmp6Header::kTypeEchoRequest, Icmp6Header::kTypeEchoReply,
    };

    using SendQueueTask = TaskletIn<Ip6, &Ip6::HandleSendQueue>;

    bool mReceiveFilterEnabled;
#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE
    bool mTmfOriginFilterEnabled;
#endif
    Callback<ReceiveCallback> mReceiveCallback;
#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
    Callback<Ip4ReceiveCallback> mIp4ReceiveCallback;
#endif
    PriorityQueue mSendQueue;
    SendQueueTask mSendQueueTask;
    Icmp          mIcmp;
    Udp           mUdp;
    Mpl           mMpl;
#if OPENTHREAD_CONFIG_TCP_ENABLE
    Tcp mTcp;
#endif
#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    MessageQueue mReassemblyList;
#endif
#if OPENTHREAD_CONFIG_IP6_BR_COUNTERS_ENABLE
    BrCounters mBrCounters;
#endif
#if OPENTHREAD_CONFIG_IP6_TESTING_API_ENABLE
    Callback<ThreadNetifRxHook> mThreadNetifRxHook;
#endif
};

/**
 * Represents parsed IPv6 header along with UDP/TCP/ICMP6 headers from a received message/frame.
 */
class Headers : private Clearable<Headers>
{
    friend class Clearable<Headers>;

public:
    /**
     * Parses the IPv6 and UDP/TCP/ICMP6 headers from a given message.
     *
     * @param[in] aMessage   The message to parse the headers from.
     *
     * @retval kErrorNone    The headers are parsed successfully.
     * @retval kErrorParse   Failed to parse the headers.
     */
    Error ParseFrom(const Message &aMessage);

    /**
     * Decompresses lowpan frame and parses the IPv6 and UDP/TCP/ICMP6 headers.
     *
     * @param[in]  aMessage         The message from which to read the lowpan frame.
     * @param[in]  aOffset          The offset in @p aMessage to start reading the frame.
     * @param[in]  aMacAddrs        The MAC source and destination addresses.
     *
     * @retval kErrorNone           Successfully decompressed and parsed IPv6 and UDP/TCP/ICMP6 headers.
     * @retval kErrorNotFound       Lowpan frame is a next fragment and does not contain IPv6 headers.
     * @retval kErrorParse          Failed to parse the headers.
     */
    Error DecompressFrom(const Message &aMessage, uint16_t aOffset, const Mac::Addresses &aMacAddrs);

    /**
     * Decompresses lowpan frame and parses the IPv6 and UDP/TCP/ICMP6 headers.
     *
     * @param[in]  aFrameData       The lowpan frame data.
     * @param[in]  aMacAddrs        The MAC source and destination addresses.
     * @param[in]  aInstance        The OpenThread instance.
     *
     * @retval kErrorNone           Successfully decompressed and parsed IPv6 and UDP/TCP/ICMP6 headers.
     * @retval kErrorNotFound       Lowpan frame is a next fragment and does not contain IPv6 headers.
     * @retval kErrorParse          Failed to parse the headers.
     */
    Error DecompressFrom(const FrameData &aFrameData, const Mac::Addresses &aMacAddrs, Instance &aInstance);

    /**
     * Returns the IPv6 header.
     *
     * @returns The IPv6 header.
     */
    const Header &GetIp6Header(void) const { return mIp6Header; }

    /**
     * Returns the IP protocol number from IPv6 Next Header field.
     *
     * @returns The IP protocol number.
     */
    uint8_t GetIpProto(void) const { return mIp6Header.GetNextHeader(); }

    /**
     * Returns the IPv6 Payload Length value.
     *
     * @returns The IPv6 Payload Length value.
     */
    uint16_t GetIpLength(void) const { return mIp6Header.GetPayloadLength(); }

    /**
     * Returns the IPv6 Hop Limit value.
     *
     * @returns The IPv6 Hop Limit value.
     */
    uint8_t GetIpHopLimit(void) const { return mIp6Header.GetHopLimit(); }

    /**
     * Returns the 2-bit Explicit Congestion Notification (ECN) from Traffic Class field from IPv6 header.
     *
     * @returns The ECN value.
     */
    Ecn GetEcn(void) const { return mIp6Header.GetEcn(); }

    /**
     * Indicates if the protocol number from IPv6 header is UDP.
     *
     * @retval TRUE   If the protocol number in IPv6 header is UDP.
     * @retval FALSE  If the protocol number in IPv6 header is not UDP.
     */
    bool IsUdp(void) const { return GetIpProto() == kProtoUdp; }

    /**
     * Indicates if the protocol number from IPv6 header is TCP.
     *
     * @retval TRUE   If the protocol number in IPv6 header is TCP.
     * @retval FALSE  If the protocol number in IPv6 header is not TCP.
     */
    bool IsTcp(void) const { return GetIpProto() == kProtoTcp; }

    /**
     * Indicates if the protocol number from IPv6 header is ICMPv6.
     *
     * @retval TRUE   If the protocol number in IPv6 header is ICMPv6.
     * @retval FALSE  If the protocol number in IPv6 header is not ICMPv6.
     */
    bool IsIcmp6(void) const { return GetIpProto() == kProtoIcmp6; }

    /**
     * Returns the source IPv6 address from IPv6 header.
     *
     * @returns The source IPv6 address.
     */
    const Address &GetSourceAddress(void) const { return mIp6Header.GetSource(); }

    /**
     * Returns the destination IPv6 address from IPv6 header.
     *
     * @returns The destination IPv6 address.
     */
    const Address &GetDestinationAddress(void) const { return mIp6Header.GetDestination(); }

    /**
     * Returns the UDP header.
     *
     * MUST be used when `IsUdp() == true`. Otherwise its behavior is undefined
     *
     * @returns The UDP header.
     */
    const UdpHeader &GetUdpHeader(void) const { return mHeader.mUdp; }

    /**
     * Returns the TCP header.
     *
     * MUST be used when `IsTcp() == true`. Otherwise its behavior is undefined
     *
     * @returns The TCP header.
     */
    const TcpHeader &GetTcpHeader(void) const { return mHeader.mTcp; }

    /**
     * Returns the ICMPv6 header.
     *
     * MUST be used when `IsIcmp6() == true`. Otherwise its behavior is undefined
     *
     * @returns The ICMPv6 header.
     */
    const Icmp6Header &GetIcmpHeader(void) const { return mHeader.mIcmp; }

    /**
     * Returns the source port number if header is UDP or TCP, or zero otherwise
     *
     * @returns The source port number under UDP / TCP or zero.
     */
    uint16_t GetSourcePort(void) const;

    /**
     * Sets the source port number if the header is UDP or TCP, does nothing otherwise
     *
     * @param[in]  aSrcPort  The UDP / TCP source Port.
     */
    void SetSourcePort(uint16_t aSrcPort);

    /**
     * Returns the destination port number if header is UDP or TCP, or zero otherwise.
     *
     * @returns The destination port number under UDP / TCP or zero.
     */
    uint16_t GetDestinationPort(void) const;

    /**
     * Returns the checksum values from corresponding UDP, TCP, or ICMPv6 header.
     *
     * @returns The checksum value.
     */
    uint16_t GetChecksum(void) const;

private:
    Header mIp6Header;
    union
    {
        UdpHeader   mUdp;
        TcpHeader   mTcp;
        Icmp6Header mIcmp;
    } mHeader;
};

/**
 * @}
 */

} // namespace Ip6
} // namespace ot

#endif // OT_CORE_NET_IP6_HPP_
