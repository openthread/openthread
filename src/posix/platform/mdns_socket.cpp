/*
 *  Copyright (c) 2024, The OpenThread Authors.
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

#ifdef __APPLE__
#define __APPLE_USE_RFC_3542
#endif

#include "mdns_socket.hpp"

#if OPENTHREAD_CONFIG_MULTICAST_DNS_ENABLE

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/rtnetlink.h>
#endif
#ifndef IP_PKTINFO
#include <net/if_dl.h>
#endif
#if (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_ROUTE_SOCKET)
#include <net/route.h>
#endif

#include <openthread/platform/time.h>

#include "ip6_utils.hpp"
#include "platform-posix.h"
#include "utils.hpp"
#include "common/code_utils.hpp"

extern "C" otError otPlatMdnsSetListeningEnabled(otInstance *aInstance, bool aEnable, uint32_t aInfraIfIndex)
{
    return ot::Posix::MdnsSocket::Get().SetListeningEnabled(aInstance, aEnable, aInfraIfIndex);
}

extern "C" void otPlatMdnsSendMulticast(otInstance *aInstance, otMessage *aMessage, uint32_t aInfraIfIndex)
{
    OT_UNUSED_VARIABLE(aInstance);
    return ot::Posix::MdnsSocket::Get().SendMulticast(aMessage, aInfraIfIndex);
}

extern "C" void otPlatMdnsSendUnicast(otInstance *aInstance, otMessage *aMessage, const otPlatMdnsAddressInfo *aAddress)
{
    OT_UNUSED_VARIABLE(aInstance);
    return ot::Posix::MdnsSocket::Get().SendUnicast(aMessage, aAddress);
}

namespace ot {
namespace Posix {

using namespace ot::Posix::Ip6Utils;

static bool IsLoopbackInterface(uint32_t aIfIndex);

MdnsSocket &MdnsSocket::Get(void)
{
    static MdnsSocket sInstance;

    return sInstance;
}

void MdnsSocket::Init(void)
{
    mEnabled      = false;
    mInfraIfIndex = 0;
    mFd6          = -1;
    mFd4          = -1;
    mPendingIp6Tx = 0;
    mPendingIp4Tx = 0;

    mIsInfraIfLoopback = false;
    mNumOnLinkPrefixes = 0;

    // mDNS multicast IPv6 address "ff02::fb"
    memset(&mMulticastIp6Address, 0, sizeof(otIp6Address));
    mMulticastIp6Address.mFields.m8[0]  = 0xff;
    mMulticastIp6Address.mFields.m8[1]  = 0x02;
    mMulticastIp6Address.mFields.m8[15] = 0xfb;

    // mDNS multicast IPv4 address "224.0.0.251"
    memset(&mMulticastIp4Address, 0, sizeof(otIp4Address));
    mMulticastIp4Address.mFields.m8[0] = 224;
    mMulticastIp4Address.mFields.m8[3] = 251;

    memset(&mTxQueue, 0, sizeof(mTxQueue));

#if OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_NETLINK
    mNetlinkFd = -1;
#endif
#if OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_ROUTE_SOCKET
    mRouteFd = -1;
#endif
}

void MdnsSocket::SetUp(void)
{
    otMessageQueueInit(&mTxQueue);
    Mainloop::Manager::Get().Add(*this);
}

void MdnsSocket::TearDown(void)
{
    Mainloop::Manager::Get().Remove(*this);

    if (mEnabled)
    {
        ClearTxQueue();
        mEnabled = false;
    }
}

void MdnsSocket::Deinit(void)
{
    StopAddressMonitoring();
    CloseIp4Socket();
    CloseIp6Socket();
}

void MdnsSocket::Update(Mainloop::Context &aContext)
{
    VerifyOrExit(mEnabled);

    Mainloop::AddToReadFdSet(mFd6, aContext);
    Mainloop::AddToReadFdSet(mFd4, aContext);

    if (mPendingIp6Tx > 0)
    {
        Mainloop::AddToWriteFdSet(mFd6, aContext);
    }

    if (mPendingIp4Tx > 0)
    {
        Mainloop::AddToWriteFdSet(mFd4, aContext);
    }

#if (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_PERIODIC)
    UpdateTimeout(aContext);
#elif (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_NETLINK)
    UpdateNetlink(aContext);
#elif (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_ROUTE_SOCKET)
    UpdateRouteSocket(aContext);
#endif

exit:
    return;
}

void MdnsSocket::Process(const Mainloop::Context &aContext)
{
    VerifyOrExit(mEnabled);

    if (Mainloop::IsFdWritable(mFd6, aContext))
    {
        SendQueuedMessages(kIp6Msg);
    }

    if (Mainloop::IsFdWritable(mFd4, aContext))
    {
        SendQueuedMessages(kIp4Msg);
    }

    if (Mainloop::IsFdReadable(mFd6, aContext))
    {
        ReceiveMessage(kIp6Msg);
    }

    if (Mainloop::IsFdReadable(mFd4, aContext))
    {
        ReceiveMessage(kIp4Msg);
    }

#if (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_PERIODIC)
    ProcessTimeout();
#elif (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_NETLINK)
    ProcessNetlink(aContext);
#elif (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_ROUTE_SOCKET)
    ProcessRouteSocket(aContext);
#endif

exit:
    return;
}

otError MdnsSocket::SetListeningEnabled(otInstance *aInstance, bool aEnable, uint32_t aInfraIfIndex)
{
    otError error = OT_ERROR_NONE;

    VerifyOrExit(aEnable != mEnabled);
    mInstance = aInstance;

    if (aEnable)
    {
        error = Enable(aInfraIfIndex);
    }
    else
    {
        Disable(aInfraIfIndex);
    }

exit:
    return error;
}

otError MdnsSocket::Enable(uint32_t aInfraIfIndex)
{
    otError error;

    SuccessOrExit(error = OpenIp4Socket(aInfraIfIndex));
    SuccessOrExit(error = JoinOrLeaveIp4MulticastGroup(/* aJoin */ true, aInfraIfIndex));

    SuccessOrExit(error = OpenIp6Socket(aInfraIfIndex));
    SuccessOrExit(error = JoinOrLeaveIp6MulticastGroup(/* aJoin */ true, aInfraIfIndex));

    mEnabled           = true;
    mInfraIfIndex      = aInfraIfIndex;
    mIsInfraIfLoopback = IsLoopbackInterface(aInfraIfIndex);

    StartAddressMonitoring();

    LogInfo("Enabled");

exit:
    if (error != OT_ERROR_NONE)
    {
        CloseIp4Socket();
        CloseIp6Socket();
    }

    return error;
}

void MdnsSocket::Disable(uint32_t aInfraIfIndex)
{
    ClearTxQueue();

    IgnoreError(JoinOrLeaveIp4MulticastGroup(/* aJoin */ false, aInfraIfIndex));
    IgnoreError(JoinOrLeaveIp6MulticastGroup(/* aJoin */ false, aInfraIfIndex));
    CloseIp4Socket();
    CloseIp6Socket();

    mEnabled           = false;
    mNumOnLinkPrefixes = 0;

    StopAddressMonitoring();

    LogInfo("Disabled");
}

void MdnsSocket::SendMulticast(otMessage *aMessage, uint32_t aInfraIfIndex)
{
    Metadata metadata;
    uint16_t length;

    VerifyOrExit(mEnabled);
    VerifyOrExit(aInfraIfIndex == mInfraIfIndex);

    length = otMessageGetLength(aMessage);

    if (length > kMaxMessageLength)
    {
        LogWarn("Multicast msg length %u is longer than max %u", length, kMaxMessageLength);
        ExitNow();
    }

    metadata.mIp6Address = mMulticastIp6Address;
    metadata.mIp6Port    = kMdnsPort;
    metadata.mIp4Address = mMulticastIp4Address;
    metadata.mIp4Port    = kMdnsPort;

    SuccessOrExit(otMessageAppend(aMessage, &metadata, sizeof(Metadata)));

    mPendingIp4Tx++;
    mPendingIp6Tx++;

    otMessageQueueEnqueue(&mTxQueue, aMessage);
    aMessage = NULL;

exit:
    if (aMessage != NULL)
    {
        otMessageFree(aMessage);
    }
}

void MdnsSocket::SendUnicast(otMessage *aMessage, const otPlatMdnsAddressInfo *aAddress)
{
    bool     isIp4 = false;
    Metadata metadata;
    uint16_t length;

    VerifyOrExit(mEnabled);
    VerifyOrExit(aAddress->mInfraIfIndex == mInfraIfIndex);
    VerifyOrExit(aAddress->mPort != 0);

    length = otMessageGetLength(aMessage);

    if (length > kMaxMessageLength)
    {
        LogWarn("Unicast msg length %u is longer than max %u", length, kMaxMessageLength);
        ExitNow();
    }

    memset(&metadata, 0, sizeof(Metadata));

    if (otIp4FromIp4MappedIp6Address(&aAddress->mAddress, &metadata.mIp4Address) == OT_ERROR_NONE)
    {
        isIp4             = true;
        metadata.mIp4Port = aAddress->mPort;
        metadata.mIp6Port = 0;
    }
    else
    {
        metadata.mIp6Address = aAddress->mAddress;
        metadata.mIp4Port    = 0;
        metadata.mIp6Port    = aAddress->mPort;
    }

    SuccessOrExit(otMessageAppend(aMessage, &metadata, sizeof(Metadata)));

    if (isIp4)
    {
        mPendingIp4Tx++;
    }
    else
    {
        mPendingIp6Tx++;
    }

    otMessageQueueEnqueue(&mTxQueue, aMessage);
    aMessage = NULL;

exit:
    if (aMessage != NULL)
    {
        otMessageFree(aMessage);
    }
}

void MdnsSocket::ClearTxQueue(void)
{
    otMessage *message;

    while ((message = otMessageQueueGetHead(&mTxQueue)) != NULL)
    {
        otMessageQueueDequeue(&mTxQueue, message);
        otMessageFree(message);
    }

    mPendingIp4Tx = 0;
    mPendingIp6Tx = 0;
}

void MdnsSocket::SendQueuedMessages(MsgType aMsgType)
{
    otMessage *message;
    otMessage *nextMessage;

    switch (aMsgType)
    {
    case kIp6Msg:
        VerifyOrExit(mPendingIp6Tx > 0);
        break;
    case kIp4Msg:
        VerifyOrExit(mPendingIp4Tx > 0);
        break;
    }

    for (message = otMessageQueueGetHead(&mTxQueue); message != NULL; message = nextMessage)
    {
        bool                isTxPending = false;
        uint16_t            length;
        uint16_t            offset;
        int                 bytesSent;
        Metadata            metadata;
        uint8_t             buffer[kMaxMessageLength];
        struct sockaddr_in6 addr6;
        struct sockaddr_in  addr;

        nextMessage = otMessageQueueGetNext(&mTxQueue, message);

        length = otMessageGetLength(message);

        offset = length - sizeof(Metadata);
        length -= sizeof(Metadata);

        otMessageRead(message, offset, &metadata, sizeof(Metadata));

        switch (aMsgType)
        {
        case kIp6Msg:
            isTxPending = (metadata.mIp6Port != 0);
            break;
        case kIp4Msg:
            isTxPending = (metadata.mIp4Port != 0);
            break;
        }

        if (!isTxPending)
        {
            continue;
        }

        otMessageRead(message, 0, buffer, length);

        switch (aMsgType)
        {
        case kIp6Msg:
            memset(&addr6, 0, sizeof(addr6));
            addr6.sin6_family = AF_INET6;
            addr6.sin6_port   = htons(metadata.mIp6Port);
            CopyIp6AddressTo(metadata.mIp6Address, &addr6.sin6_addr);

            if (IsIp6AddressLinkLocal(metadata.mIp6Address))
            {
                addr6.sin6_scope_id = mInfraIfIndex;
            }

            bytesSent = sendto(mFd6, buffer, length, 0, reinterpret_cast<struct sockaddr *>(&addr6), sizeof(addr6));

            if (bytesSent < 0)
            {
                if ((errno == EAGAIN) || (errno == EWOULDBLOCK) || (errno == ENOBUFS) || (errno == EINTR))
                {
                    ExitNow();
                }

                LogWarn("sendto(IPv6) failed, errno:%s - dropping message", strerror(errno));
            }

            metadata.mIp6Port = 0;
            mPendingIp6Tx--;
            break;

        case kIp4Msg:
            memset(&addr, 0, sizeof(addr));
            addr.sin_family = AF_INET;
            addr.sin_port   = htons(metadata.mIp4Port);
            memcpy(&addr.sin_addr.s_addr, &metadata.mIp4Address, sizeof(otIp4Address));
            bytesSent = sendto(mFd4, buffer, length, 0, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr));

            if (bytesSent < 0)
            {
                if ((errno == EAGAIN) || (errno == EWOULDBLOCK) || (errno == ENOBUFS) || (errno == EINTR))
                {
                    ExitNow();
                }

                LogWarn("sendto(IPv4) failed, errno:%s - dropping message", strerror(errno));
            }

            metadata.mIp4Port = 0;
            mPendingIp4Tx--;
            break;
        }

        if (metadata.CanFreeMessage())
        {
            otMessageQueueDequeue(&mTxQueue, message);
            otMessageFree(message);
        }
        else
        {
            otMessageWrite(message, offset, &metadata, sizeof(Metadata));
        }
    }

exit:
    return;
}

static bool IsLoopbackInterface(uint32_t aIfIndex)
{
    static uint32_t sLastIfIndex    = 0;
    static bool     sLastIsLoopback = false;
    bool            isLoopback      = false;
    struct ifreq    ifr;

    VerifyOrExit(aIfIndex != 0);

    if (aIfIndex == sLastIfIndex)
    {
        isLoopback = sLastIsLoopback;
        ExitNow();
    }

    memset(&ifr, 0, sizeof(ifr));
    VerifyOrExit(if_indextoname(aIfIndex, ifr.ifr_name) != nullptr);

    if (strcmp(ifr.ifr_name, "lo") == 0)
    {
        isLoopback = true;
    }
    else
    {
        int fd = SocketWithCloseExec(AF_INET, SOCK_DGRAM, 0, kSocketBlock);

        if (fd >= 0)
        {
            if (ioctl(fd, SIOCGIFFLAGS, &ifr) == 0)
            {
                isLoopback = ((ifr.ifr_flags & IFF_LOOPBACK) != 0);
            }

            close(fd);
        }
    }

    sLastIfIndex    = aIfIndex;
    sLastIsLoopback = isLoopback;

exit:
    return isLoopback;
}

static bool IsMulticastAddress(const otIp6Address &aAddress)
{
    otIp4Address ip4Address;

    return (otIp4FromIp4MappedIp6Address(&aAddress, &ip4Address) == OT_ERROR_NONE)
               ? ((ip4Address.mFields.m8[0] & 0xf0) == 0xe0)
               : IsIp6AddressMulticast(aAddress);
}

static void ReadIp4MappedAddressFrom(const struct in_addr &aIp4Address, otIp6Address &aIp6Address)
{
    otIp4Address ip4Address;

    memcpy(&ip4Address, &aIp4Address, sizeof(ip4Address));
    otIp4ToIp4MappedIp6Address(&ip4Address, &aIp6Address);
}

// Linux passes the TTL of an IPv4 message as an `int` of type `IP_TTL`, the BSDs as a byte of type `IP_RECVTTL`.
#ifdef __linux__
typedef int          Ip4Ttl;
static constexpr int kIp4TtlControlType = IP_TTL;
#else
typedef uint8_t      Ip4Ttl;
static constexpr int kIp4TtlControlType = IP_RECVTTL;
#endif

// Information from the control messages of a received message, zero when it is not there.
struct RxInfo
{
    uint32_t     mIfIndex;     // The interface the message was received on.
    otIp6Address mDestAddress; // The destination address, in IPv4-mapped IPv6 format for IPv4.
    int          mHopLimit;    // The hop limit, or the TTL for IPv4.
};

template <typename ValueType>
static bool ReadControlMessage(struct cmsghdr &aHeader, ValueType &aValue, size_t aOffset = 0)
{
    bool isValid = (aHeader.cmsg_len >= CMSG_LEN(aOffset + sizeof(ValueType)));

    if (isValid)
    {
        memcpy(&aValue, CMSG_DATA(&aHeader) + aOffset, sizeof(ValueType));
    }

    return isValid;
}

static void ReadIp6ControlMessage(struct cmsghdr &aHeader, RxInfo &aRxInfo)
{
    struct in6_pktinfo pktinfo;

    switch (aHeader.cmsg_type)
    {
    case IPV6_PKTINFO:
        VerifyOrExit(ReadControlMessage(aHeader, pktinfo));
        ReadIp6AddressFrom(&pktinfo.ipi6_addr, aRxInfo.mDestAddress);
        aRxInfo.mIfIndex = static_cast<uint32_t>(pktinfo.ipi6_ifindex);
        break;

    case IPV6_HOPLIMIT:
        VerifyOrExit(ReadControlMessage(aHeader, aRxInfo.mHopLimit));
        break;
    }

exit:
    return;
}

static void ReadIp4ControlMessage(struct cmsghdr &aHeader, RxInfo &aRxInfo)
{
    Ip4Ttl ttl;
#ifdef IP_PKTINFO
    struct in_pktinfo pktinfo;
#else
    struct in_addr                   destAddress;
    decltype(sockaddr_dl::sdl_index) ifIndex;
#endif

    switch (aHeader.cmsg_type)
    {
#ifdef IP_PKTINFO
    case IP_PKTINFO:
        VerifyOrExit(ReadControlMessage(aHeader, pktinfo));
        ReadIp4MappedAddressFrom(pktinfo.ipi_addr, aRxInfo.mDestAddress);
        aRxInfo.mIfIndex = static_cast<uint32_t>(pktinfo.ipi_ifindex);
        break;
#else
    case IP_RECVDSTADDR:
        VerifyOrExit(ReadControlMessage(aHeader, destAddress));
        ReadIp4MappedAddressFrom(destAddress, aRxInfo.mDestAddress);
        break;

    case IP_RECVIF:
        // A `sockaddr_dl` that can be shorter than its declaration.
        VerifyOrExit(ReadControlMessage(aHeader, ifIndex, offsetof(struct sockaddr_dl, sdl_index)));
        aRxInfo.mIfIndex = ifIndex;
        break;
#endif

    case kIp4TtlControlType:
        VerifyOrExit(ReadControlMessage(aHeader, ttl));
        aRxInfo.mHopLimit = ttl;
        break;
    }

exit:
    return;
}

static void ReadRxInfo(struct msghdr &aMsg, RxInfo &aRxInfo)
{
    memset(&aRxInfo, 0, sizeof(aRxInfo));

    for (struct cmsghdr *cmsg = CMSG_FIRSTHDR(&aMsg); cmsg != nullptr; cmsg = CMSG_NXTHDR(&aMsg, cmsg))
    {
        switch (cmsg->cmsg_level)
        {
        case IPPROTO_IPV6:
            ReadIp6ControlMessage(*cmsg, aRxInfo);
            break;
        case IPPROTO_IP:
            ReadIp4ControlMessage(*cmsg, aRxInfo);
            break;
        }
    }
}

bool MdnsSocket::IsMdnsMulticastAddress(const otIp6Address &aAddress) const
{
    otIp6Address ip4MappedAddress;

    otIp4ToIp4MappedIp6Address(&mMulticastIp4Address, &ip4MappedAddress);

    return otIp6IsAddressEqual(&aAddress, &mMulticastIp6Address) || otIp6IsAddressEqual(&aAddress, &ip4MappedAddress);
}

void MdnsSocket::ReceiveMessage(MsgType aMsgType)
{
    otMessage                   *message = nullptr;
    uint8_t                      buffer[kMaxMessageLength];
    otPlatMdnsAddressInfo        addrInfo;
    uint16_t                     length = 0;
    struct sockaddr_storage      peerAddr;
    struct iovec                 iov;
    struct msghdr                msg;
    alignas(struct cmsghdr) char cmsgBuffer[1024];
    ssize_t                      rval;
    RxInfo                       rxInfo;
    bool                         isLoopback;
    bool                         isUnicast;

    memset(&addrInfo, 0, sizeof(addrInfo));
    memset(&peerAddr, 0, sizeof(peerAddr));
    memset(&msg, 0, sizeof(msg));
    memset(cmsgBuffer, 0, sizeof(cmsgBuffer));

    iov.iov_base       = buffer;
    iov.iov_len        = sizeof(buffer);
    msg.msg_name       = &peerAddr;
    msg.msg_namelen    = sizeof(peerAddr);
    msg.msg_iov        = &iov;
    msg.msg_iovlen     = 1;
    msg.msg_control    = cmsgBuffer;
    msg.msg_controllen = sizeof(cmsgBuffer);

    switch (aMsgType)
    {
    case kIp6Msg:
        rval = recvmsg(mFd6, &msg, 0);
        VerifyOrExit(rval >= 0, LogCrit("recvmsg() for IPv6 socket failed, errno: %s", strerror(errno)));
        length = static_cast<uint16_t>(rval);
        break;

    case kIp4Msg:
        rval = recvmsg(mFd4, &msg, 0);
        VerifyOrExit(rval >= 0, LogCrit("recvmsg() for IPv4 socket failed, errno: %s", strerror(errno)));
        length = static_cast<uint16_t>(rval);
        break;
    }

    VerifyOrExit(length > 0);

    ReadRxInfo(msg, rxInfo);

    // Without the destination address, a multicast message cannot be told from a unicast one.
    VerifyOrExit(!IsIp6AddressUnspecified(rxInfo.mDestAddress));

    isLoopback = (rxInfo.mIfIndex == mInfraIfIndex) ? mIsInfraIfLoopback : IsLoopbackInterface(rxInfo.mIfIndex);
    VerifyOrExit((rxInfo.mIfIndex == mInfraIfIndex) || isLoopback);

    switch (aMsgType)
    {
    case kIp6Msg:
    {
        struct sockaddr_in6 *sockaddr6 = reinterpret_cast<struct sockaddr_in6 *>(&peerAddr);

        ReadIp6AddressFrom(&sockaddr6->sin6_addr, addrInfo.mAddress);
        addrInfo.mPort = ntohs(sockaddr6->sin6_port);
        break;
    }

    case kIp4Msg:
    {
        struct sockaddr_in *sockaddr = reinterpret_cast<struct sockaddr_in *>(&peerAddr);

        otIp4ToIp4MappedIp6Address(reinterpret_cast<otIp4Address *>(&sockaddr->sin_addr.s_addr), &addrInfo.mAddress);
        addrInfo.mPort = ntohs(sockaddr->sin_port);
        break;
    }
    }

    isUnicast = !IsMdnsMulticastAddress(rxInfo.mDestAddress);

    if (isUnicast)
    {
        // The message is for another multicast group that the host has joined.
        VerifyOrExit(!IsMulticastAddress(rxInfo.mDestAddress));

        // RFC 6762 - section 11. A message sent to the mDNS multicast address is from the local link whatever its
        // source address is. A unicast message must have a source address on the local link, and the hop limit that
        // mDNS messages are sent with, which no longer is 255 once a router has forwarded the message. A message on
        // the loopback interface is from this host.
        if (((rxInfo.mHopLimit != kHopLimit) || !IsOnLink(addrInfo.mAddress)) && !isLoopback)
        {
            char string[OT_IP6_ADDRESS_STRING_SIZE];

            otIp6AddressToString(&addrInfo.mAddress, string, sizeof(string));
            LogDebg("Dropped unicast message from %s (hop limit %d), not on local link", string, rxInfo.mHopLimit);
            ExitNow();
        }
    }

    message = otIp6NewMessage(mInstance, nullptr);
    VerifyOrExit(message != nullptr);
    SuccessOrExit(otMessageAppend(message, buffer, length));

    addrInfo.mInfraIfIndex = mInfraIfIndex;

    otPlatMdnsHandleReceive(mInstance, message, isUnicast, &addrInfo);
    message = nullptr;

exit:
    if (message != nullptr)
    {
        otMessageFree(message);
    }
}

//---------------------------------------------------------------------------------------------------------------------
// On-link prefixes of infra netif

template <typename SockAddrType> static void ReadSockAddr(const struct sockaddr &aSockAddr, SockAddrType &aCopy)
{
    size_t length = sizeof(SockAddrType);

#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__)
    // A BSD netmask can end after its last non-zero byte, `sa_len` tells how many bytes there are.
    if (length > aSockAddr.sa_len)
    {
        length = aSockAddr.sa_len;
    }
#endif

    memset(&aCopy, 0, sizeof(aCopy));
    memcpy(&aCopy, &aSockAddr, length);
}

static bool ReadPrefix(const struct ifaddrs &aIfAddr, otIp6Prefix &aPrefix)
{
    static constexpr uint8_t kIp4MappedPrefixLength = 96;

    bool         isValid   = false;
    uint8_t      minLength = 0;
    otIp6Address mask;
    otIp6Address fullMask;

    VerifyOrExit((aIfAddr.ifa_addr != nullptr) && (aIfAddr.ifa_netmask != nullptr));

    memset(&fullMask, 0xff, sizeof(fullMask));
    mask = fullMask;

    switch (aIfAddr.ifa_addr->sa_family)
    {
    case AF_INET6:
    {
        struct sockaddr_in6 addr6;
        struct sockaddr_in6 mask6;

        ReadSockAddr(*aIfAddr.ifa_addr, addr6);
        ReadSockAddr(*aIfAddr.ifa_netmask, mask6);

        // A BSD kernel can embed the interface index in bytes 2 and 3 of a link-local address.
        if (IN6_IS_ADDR_LINKLOCAL(&addr6.sin6_addr))
        {
            addr6.sin6_addr.s6_addr[2] = 0;
            addr6.sin6_addr.s6_addr[3] = 0;
        }

        ReadIp6AddressFrom(&addr6.sin6_addr, aPrefix.mPrefix);
        ReadIp6AddressFrom(&mask6.sin6_addr, mask);
        break;
    }

    case AF_INET:
    {
        struct sockaddr_in addr4;
        struct sockaddr_in mask4;

        ReadSockAddr(*aIfAddr.ifa_addr, addr4);
        ReadSockAddr(*aIfAddr.ifa_netmask, mask4);

        // The IPv4 mask is the end of the mask for the IPv4-mapped IPv6 format.
        ReadIp4MappedAddressFrom(addr4.sin_addr, aPrefix.mPrefix);
        memcpy(&mask.mFields.m32[3], &mask4.sin_addr, sizeof(mask4.sin_addr));
        minLength = kIp4MappedPrefixLength;
        break;
    }

    default:
        ExitNow();
    }

    aPrefix.mLength = otIp6PrefixMatch(&mask, &fullMask);

    // With an empty netmask every address would be on-link.
    VerifyOrExit(aPrefix.mLength > minLength);
    isValid = true;

exit:
    return isValid;
}

void MdnsSocket::UpdateOnLinkPrefixes(void)
{
    struct ifaddrs *ifAddrs = nullptr;

    VerifyOrExit(getifaddrs(&ifAddrs) == 0, LogWarn("Failed to get on-link prefixes: %s", strerror(errno)));
    UpdateOnLinkPrefixes(ifAddrs);

exit:
    if (ifAddrs != nullptr)
    {
        freeifaddrs(ifAddrs);
    }
}

void MdnsSocket::UpdateOnLinkPrefixes(const struct ifaddrs *aIfAddrs)
{
    mNumOnLinkPrefixes = 0;

    for (const struct ifaddrs *addr = aIfAddrs; addr != nullptr; addr = addr->ifa_next)
    {
        otIp6Prefix prefix;

        if ((if_nametoindex(addr->ifa_name) == mInfraIfIndex) && ReadPrefix(*addr, prefix))
        {
            AddOnLinkPrefix(prefix);
        }
    }
}

void MdnsSocket::AddOnLinkPrefix(const otIp6Prefix &aPrefix)
{
    // Addresses commonly share a prefix.
    for (uint8_t i = 0; i < mNumOnLinkPrefixes; i++)
    {
        VerifyOrExit(!otIp6ArePrefixesEqual(&mOnLinkPrefixes[i], &aPrefix));
    }

    VerifyOrExit(mNumOnLinkPrefixes < kMaxOnLinkPrefixes, LogWarn("Too many on-link prefixes"));
    mOnLinkPrefixes[mNumOnLinkPrefixes++] = aPrefix;

exit:
    return;
}

bool MdnsSocket::IsOnLink(const otIp6Address &aAddress) const
{
    bool isOnLink = false;

    for (uint8_t i = 0; i < mNumOnLinkPrefixes; i++)
    {
        if (otIp6PrefixMatch(&aAddress, &mOnLinkPrefixes[i].mPrefix) >= mOnLinkPrefixes[i].mLength)
        {
            isOnLink = true;
            break;
        }
    }

    return isOnLink;
}

//---------------------------------------------------------------------------------------------------------------------
// Monitoring address on infra netif

void MdnsSocket::ReportInfraIfAddresses(void)
{
    struct ifaddrs *ifAddrs = nullptr;

#if (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_PERIODIC)
    mNextReportTime = otPlatTimeGet() + kAddrMonitorPeriod * OT_US_PER_MS;
#endif

    if (getifaddrs(&ifAddrs) < 0)
    {
        LogWarn("Failed to get netif addresses: %s", strerror(errno));
        ExitNow();
    }

    UpdateOnLinkPrefixes(ifAddrs);

    otPlatMdnsHandleHostAddressRemoveAll(mInstance, mInfraIfIndex);

    for (struct ifaddrs *addr = ifAddrs; addr != nullptr; addr = addr->ifa_next)
    {
        otIp6Address ip6Addr;
        otIp4Address ip4Addr;

        if ((addr->ifa_addr == nullptr) || (if_nametoindex(addr->ifa_name) != mInfraIfIndex))
        {
            continue;
        }

        if (addr->ifa_addr->sa_family == AF_INET6)
        {
            ReadIp6AddressFrom(&reinterpret_cast<sockaddr_in6 *>(addr->ifa_addr)->sin6_addr, ip6Addr);
        }
        else if (addr->ifa_addr->sa_family == AF_INET)
        {
            memcpy(&ip4Addr, &reinterpret_cast<sockaddr_in *>(addr->ifa_addr)->sin_addr.s_addr, sizeof(otIp4Address));
            otIp4ToIp4MappedIp6Address(&ip4Addr, &ip6Addr);
        }
        else
        {
            continue;
        }

        otPlatMdnsHandleHostAddressEvent(mInstance, &ip6Addr, /* aAdded */ true, mInfraIfIndex);
    }

exit:
    if (ifAddrs != nullptr)
    {
        freeifaddrs(ifAddrs);
    }
}

#if (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_PERIODIC)

void MdnsSocket::StartAddressMonitoring(void) { ReportInfraIfAddresses(); }

void MdnsSocket::StopAddressMonitoring(void) {}

void MdnsSocket::UpdateTimeout(Mainloop::Context &aContext)
{
    uint64_t now       = otPlatTimeGet();
    uint64_t remaining = 1;

    if (mNextReportTime > now)
    {
        remaining = mNextReportTime - now;
    }

    Mainloop::SetTimeoutIfEarlier(remaining, aContext);
}

void MdnsSocket::ProcessTimeout(void)
{
    if (mNextReportTime <= otPlatTimeGet())
    {
        ReportInfraIfAddresses();
    }
}

#endif // (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_PERIODIC)

//- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

#if (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_NETLINK)

void MdnsSocket::StartAddressMonitoring(void)
{
    int                rval;
    struct sockaddr_nl addr;

    mNetlinkFd = SocketWithCloseExec(AF_NETLINK, SOCK_DGRAM, NETLINK_ROUTE, kSocketBlock);
    VerifyOrDie(mNetlinkFd >= 0, OT_EXIT_ERROR_ERRNO);

    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_groups = RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR;

    rval = bind(mNetlinkFd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr));
    VerifyOrDie(rval == 0, OT_EXIT_ERROR_ERRNO);

    ReportInfraIfAddresses();
}

void MdnsSocket::StopAddressMonitoring(void)
{
    if (mNetlinkFd >= 0)
    {
        close(mNetlinkFd);
    }

    mNetlinkFd = -1;
}

void MdnsSocket::UpdateNetlink(Mainloop::Context &aContext) const { Mainloop::AddToReadFdSet(mNetlinkFd, aContext); }

void MdnsSocket::ProcessNetlink(const Mainloop::Context &aContext)
{
    static const size_t kBufSize = 8192;

    union NetlinkMessage
    {
        struct nlmsghdr mHeader;
        uint8_t         mBuffer[kBufSize];
    };

    NetlinkMessage rcvMsg;
    ssize_t        len;

    VerifyOrExit(mNetlinkFd >= 0);

    VerifyOrExit(Mainloop::IsFdReadable(mNetlinkFd, aContext));

    len = recv(mNetlinkFd, rcvMsg.mBuffer, sizeof(rcvMsg.mBuffer), 0);

    if (len < 0)
    {
        int error = errno;

        LogCrit("Failed to receive netlink message: %s", strerror(error));

        // ENOBUFS: the kernel dropped messages; the addresses are re-read in full instead.
        VerifyOrExit(error == ENOBUFS);
        ReportInfraIfAddresses();
        ExitNow();
    }

    VerifyOrExit(static_cast<size_t>(len) <= sizeof(rcvMsg.mBuffer));
    VerifyOrExit(len >= static_cast<ssize_t>(sizeof(nlmsghdr)));

    for (struct nlmsghdr *msg = &rcvMsg.mHeader; IsNetlinkMessageOk(msg, len); msg = NLMSG_NEXT(msg, len))
    {
        switch (msg->nlmsg_type)
        {
        case RTM_NEWADDR:
        case RTM_DELADDR:
            ProcessNetlinkAddrEvent(msg);
            break;
        case NLMSG_ERROR:
            LogWarn("netlink error:%d", reinterpret_cast<struct nlmsgerr *>(NLMSG_DATA(msg))->error);
            break;
        case NLMSG_DONE:
            ExitNow();
        }
    }

exit:
    return;
}

void MdnsSocket::ProcessNetlinkAddrEvent(void *aNetlinkMsg)
{
    struct nlmsghdr  *msg     = static_cast<struct nlmsghdr *>(aNetlinkMsg);
    struct ifaddrmsg *addrmsg = reinterpret_cast<struct ifaddrmsg *>(NLMSG_DATA(msg));
    bool              added   = (msg->nlmsg_type == RTM_NEWADDR);
    int               len;
    struct rtattr    *rta;
    otIp6Address      ip6Addr;
    otIp4Address      ip4Addr;

    // verify that the message length (msg->nlmsg_len) is at least large enough to contain the ifaddrmsg header before
    // accessing its fields or calculating the payload length.
    VerifyOrExit(msg->nlmsg_len >= NLMSG_LENGTH(sizeof(struct ifaddrmsg)));

    VerifyOrExit(addrmsg->ifa_index == mInfraIfIndex);

    switch (addrmsg->ifa_family)
    {
    case AF_INET6:
    case AF_INET:
        break;
    default:
        ExitNow();
    }

    UpdateOnLinkPrefixes();

    // Use a signed remaining length as required by RTA_OK / RTA_NEXT.
    len = static_cast<int>(IFA_PAYLOAD(msg));

    for (rta = reinterpret_cast<struct rtattr *>(IFA_RTA(addrmsg)); RTA_OK(rta, len); rta = RTA_NEXT(rta, len))
    {
        switch (rta->rta_type)
        {
        case IFA_ADDRESS:
        case IFA_LOCAL:
            if (addrmsg->ifa_family == AF_INET6)
            {
                if (RTA_PAYLOAD(rta) < sizeof(otIp6Address))
                {
                    continue;
                }

                ReadIp6AddressFrom(RTA_DATA(rta), ip6Addr);
            }
            else
            {
                if (RTA_PAYLOAD(rta) < sizeof(otIp4Address))
                {
                    continue;
                }

                memcpy(&ip4Addr, RTA_DATA(rta), sizeof(otIp4Address));
                otIp4ToIp4MappedIp6Address(&ip4Addr, &ip6Addr);
            }

            otPlatMdnsHandleHostAddressEvent(mInstance, &ip6Addr, added, mInfraIfIndex);
            break;
        }
    }

exit:
    return;
}

#endif //  (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_NETLINK)

#if (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_ROUTE_SOCKET)

// The size a socket address occupies in a routing message: its `sa_len` rounded up as the kernel rounds it, a
// `sa_len` of 0 occupying one rounding unit. The rounding unit is the kernel's (FreeBSD's SA_SIZE rounds to a
// `long`, NetBSD's RT_ROUNDUP to 64 bits, macOS to 32); the macros themselves are not usable from every
// language mode, so the unit is spelled out, as in `RouteSockaddrSize()` in netif.cpp.
static size_t RouteSockaddrSize(const struct sockaddr &aSockaddr)
{
#if defined(__FreeBSD__)
    constexpr size_t kAlign = sizeof(long);
#elif defined(__NetBSD__)
    constexpr size_t kAlign = sizeof(uint64_t);
#else
    constexpr size_t kAlign = sizeof(uint32_t);
#endif
    size_t len = aSockaddr.sa_len;

    return (len > 0) ? ((len + kAlign - 1) & ~(kAlign - 1)) : kAlign;
}

void MdnsSocket::StartAddressMonitoring(void)
{
    mRouteFd = SocketWithCloseExec(PF_ROUTE, SOCK_RAW, AF_UNSPEC, kSocketNonBlock);
    VerifyOrDie(mRouteFd >= 0, OT_EXIT_ERROR_ERRNO);

    // Where the platform can filter, receive the address messages only. Elsewhere (macOS) every
    // routing message of the host arrives and the others are ignored.
#if defined(ROUTE_FILTER)
    {
        unsigned int filter = ROUTE_FILTER(RTM_NEWADDR) | ROUTE_FILTER(RTM_DELADDR);

        VerifyOrDie(setsockopt(mRouteFd, AF_ROUTE, ROUTE_MSGFILTER, &filter, sizeof(filter)) == 0, OT_EXIT_ERROR_ERRNO);
    }
#elif defined(RO_MSGFILTER)
    {
        uint8_t filter[] = {RTM_NEWADDR, RTM_DELADDR};

        VerifyOrDie(setsockopt(mRouteFd, AF_ROUTE, RO_MSGFILTER, filter, sizeof(filter)) == 0, OT_EXIT_ERROR_ERRNO);
    }
#endif

    ReportInfraIfAddresses();
}

void MdnsSocket::StopAddressMonitoring(void)
{
    if (mRouteFd >= 0)
    {
        close(mRouteFd);
    }

    mRouteFd = -1;
}

void MdnsSocket::UpdateRouteSocket(Mainloop::Context &aContext) const { Mainloop::AddToReadFdSet(mRouteFd, aContext); }

void MdnsSocket::ProcessRouteSocket(const Mainloop::Context &aContext)
{
    // Every routing message begins with its length, the version and the type; the header that
    // follows depends on the type. The socket delivers one message per read.
    static constexpr size_t kPreludeSize =
        sizeof(rt_msghdr::rtm_msglen) + sizeof(rt_msghdr::rtm_version) + sizeof(rt_msghdr::rtm_type);
    static constexpr size_t kBufSize = 8192;

    union
    {
        rt_msghdr         mHeader;
        struct ifa_msghdr mIfaHeader; // `mBytes` is read through both headers
        uint8_t           mBytes[kBufSize];
    } buffer;
    ssize_t          rval;
    const rt_msghdr *header = &buffer.mHeader;

    VerifyOrExit(mRouteFd >= 0);
    VerifyOrExit(Mainloop::IsFdReadable(mRouteFd, aContext));

    rval = recv(mRouteFd, buffer.mBytes, sizeof(buffer.mBytes), 0);

    if (rval < 0)
    {
        int error = errno;

        VerifyOrExit((error != EAGAIN) && (error != EWOULDBLOCK) && (error != EINTR));

        // ENOBUFS: the kernel dropped messages; the addresses are re-read in full instead.
        LogWarn("Failed to receive routing message: %s", strerror(error));
        VerifyOrExit(error == ENOBUFS);
        ReportInfraIfAddresses();
        ExitNow();
    }

    VerifyOrExit(static_cast<size_t>(rval) >= kPreludeSize);
    VerifyOrExit(header->rtm_version == RTM_VERSION);
    VerifyOrExit((header->rtm_type == RTM_NEWADDR) || (header->rtm_type == RTM_DELADDR));
    VerifyOrExit(header->rtm_msglen >= sizeof(struct ifa_msghdr));
    VerifyOrExit(static_cast<size_t>(rval) >= header->rtm_msglen);

    ProcessRouteAddrEvent(buffer.mBytes, header->rtm_msglen);

exit:
    return;
}

void MdnsSocket::ProcessRouteAddrEvent(const uint8_t *aMessage, size_t aLength)
{
    const struct ifa_msghdr *ifam   = reinterpret_cast<const struct ifa_msghdr *>(aMessage);
    bool                     added  = (ifam->ifam_type == RTM_NEWADDR);
    const uint8_t           *cursor = aMessage + sizeof(struct ifa_msghdr);
    const uint8_t           *end    = aMessage + aLength;

    VerifyOrExit(ifam->ifam_index == mInfraIfIndex);

    UpdateOnLinkPrefixes();

    // The socket addresses follow the header in the order of the RTAX_* bits set in `ifam_addrs`.
    for (int index = 0; index < RTAX_MAX; index++)
    {
        const struct sockaddr *sa;

        if ((ifam->ifam_addrs & (1 << index)) == 0)
        {
            continue;
        }

        // `sa_len` and `sa_family` come first; a trimmed netmask can be shorter than `struct sockaddr`.
        VerifyOrExit(static_cast<size_t>(end - cursor) >= sizeof(sa->sa_len) + sizeof(sa->sa_family));
        sa = reinterpret_cast<const struct sockaddr *>(cursor);
        // The next address starts after the rounded-up size, which must fit as well.
        VerifyOrExit(static_cast<size_t>(end - cursor) >= RouteSockaddrSize(*sa));

        if (index == RTAX_IFA)
        {
            otIp6Address ip6Addr;

            if ((sa->sa_family == AF_INET6) && (sa->sa_len >= sizeof(struct sockaddr_in6)))
            {
                struct sockaddr_in6 sin6;

                memcpy(&sin6, sa, sizeof(sin6));

                // The kernel embeds the interface index in bytes 2 and 3 of a link-local address.
                if (IN6_IS_ADDR_LINKLOCAL(&sin6.sin6_addr))
                {
                    sin6.sin6_addr.s6_addr[2] = 0;
                    sin6.sin6_addr.s6_addr[3] = 0;
                }

                ReadIp6AddressFrom(&sin6.sin6_addr, ip6Addr);
            }
            else if ((sa->sa_family == AF_INET) && (sa->sa_len >= sizeof(struct sockaddr_in)))
            {
                struct sockaddr_in sin;
                otIp4Address       ip4Addr;

                memcpy(&sin, sa, sizeof(sin));
                memcpy(&ip4Addr, &sin.sin_addr, sizeof(ip4Addr));
                otIp4ToIp4MappedIp6Address(&ip4Addr, &ip6Addr);
            }
            else
            {
                ExitNow();
            }

            otPlatMdnsHandleHostAddressEvent(mInstance, &ip6Addr, added, mInfraIfIndex);
            ExitNow();
        }

        cursor += RouteSockaddrSize(*sa);
    }

exit:
    return;
}

#endif // (OPENTHREAD_POSIX_CONFIG_MDNS_ADDR_MONITOR == OT_POSIX_MDNS_ADDR_MONITOR_ROUTE_SOCKET)

//---------------------------------------------------------------------------------------------------------------------
// Socket helpers

otError MdnsSocket::OpenIp4Socket(uint32_t aInfraIfIndex)
{
    otError            error = OT_ERROR_FAILED;
    struct sockaddr_in addr;
    int                fd;

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    VerifyOrExit(fd >= 0, LogCrit("Failed to create IPv4 socket"));

    // For `RxInfo`: the interface, the destination address and the TTL of a received message.
#ifdef IP_PKTINFO
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IP, IP_PKTINFO, 1, "IP_PKTINFO"));
#else
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IP, IP_RECVIF, 1, "IP_RECVIF"));
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IP, IP_RECVDSTADDR, 1, "IP_RECVDSTADDR"));
#endif
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IP, IP_RECVTTL, 1, "IP_RECVTTL"));

#ifdef IP_BOUND_IF
    {
        int ifindex = static_cast<int>(aInfraIfIndex);

        SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IP, IP_BOUND_IF, ifindex, "IP_BOUND_IF"));
    }
#endif

#ifdef IP_MULTICAST_ALL
    // Linux delivers the messages of every group joined on the host by default, not only of those joined here.
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IP, IP_MULTICAST_ALL, 0, "IP_MULTICAST_ALL"));
#endif

    SuccessOrExit(error = SetSocketOption<uint8_t>(fd, IPPROTO_IP, IP_MULTICAST_TTL, 255, "IP_MULTICAST_TTL"));
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IP, IP_TTL, 255, "IP_TTL"));
    SuccessOrExit(error = SetSocketOption<uint8_t>(fd, IPPROTO_IP, IP_MULTICAST_LOOP, 1, "IP_MULTICAST_LOOP"));
    SuccessOrExit(error = SetReuseAddrPortOptions(fd));

    {
        struct ip_mreqn mreqn;

        memset(&mreqn, 0, sizeof(mreqn));
        mreqn.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
        mreqn.imr_ifindex          = aInfraIfIndex;

        SuccessOrExit(
            error = SetSocketOptionValue(fd, IPPROTO_IP, IP_MULTICAST_IF, &mreqn, sizeof(mreqn), "IP_MULTICAST_IF"));
    }

    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons(kMdnsPort);

    if (bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0)
    {
        LogCrit("bind() to mDNS port for IPv4 socket failed, errno: %s", strerror(errno));
        error = OT_ERROR_FAILED;
        ExitNow();
    }

    mFd4 = fd;

    LogInfo("Successfully opened IPv4 socket");

exit:
    return error;
}

otError MdnsSocket::JoinOrLeaveIp4MulticastGroup(bool aJoin, uint32_t aInfraIfIndex)
{
    struct ip_mreqn mreqn;

    memset(&mreqn, 0, sizeof(mreqn));
    memcpy(&mreqn.imr_multiaddr.s_addr, &mMulticastIp4Address, sizeof(otIp4Address));
    mreqn.imr_ifindex = aInfraIfIndex;

    if (aJoin)
    {
        // Suggested workaround for netif not dropping
        // a previous multicast membership.
        setsockopt(mFd4, IPPROTO_IP, IP_DROP_MEMBERSHIP, &mreqn, sizeof(mreqn));
    }

    return SetSocketOption(mFd4, IPPROTO_IP, aJoin ? IP_ADD_MEMBERSHIP : IP_DROP_MEMBERSHIP, mreqn,
                           "IP_ADD/DROP_MEMBERSHIP");
}

void MdnsSocket::CloseIp4Socket(void)
{
    if (mFd4 >= 0)
    {
        close(mFd4);
        mFd4 = -1;
    }
}

otError MdnsSocket::OpenIp6Socket(uint32_t aInfraIfIndex)
{
    otError             error = OT_ERROR_FAILED;
    struct sockaddr_in6 addr6;
    int                 fd;
    int                 ifindex = static_cast<int>(aInfraIfIndex);

    fd = socket(AF_INET6, SOCK_DGRAM, 0);
    VerifyOrExit(fd >= 0, LogCrit("Failed to create IPv4 socket"));

    // For `RxInfo`: the interface, the destination address and the hop limit of a received message.
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IPV6, IPV6_RECVPKTINFO, 1, "IPV6_RECVPKTINFO"));
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IPV6, IPV6_RECVHOPLIMIT, 1, "IPV6_RECVHOPLIMIT"));

#ifdef IPV6_BOUND_IF
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IPV6, IPV6_BOUND_IF, ifindex, "IPV6_BOUND_IF"));
#endif

#ifdef IPV6_MULTICAST_ALL
    {
        int value = 0;

        // As `IP_MULTICAST_ALL`, but new in Linux 4.20. `ReceiveMessage()` drops the messages of other groups, so an
        // older kernel is fine.
        if (setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_ALL, &value, sizeof(value)) != 0)
        {
            LogInfo("Failed to setsockopt(IPV6_MULTICAST_ALL) - errno: %s", strerror(errno));
        }
    }
#endif

    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, 255, "IPV6_MULTICAST_HOPS"));
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IPV6, IPV6_UNICAST_HOPS, 255, "IPV6_UNICAST_HOPS"));
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IPV6, IPV6_V6ONLY, 1, "IPV6_V6ONLY"));
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, ifindex, "IPV6_MULTICAST_IF"));
    SuccessOrExit(error = SetSocketOption<int>(fd, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, 1, "IPV6_MULTICAST_LOOP"));
    SuccessOrExit(error = SetReuseAddrPortOptions(fd));

    memset(&addr6, 0, sizeof(addr6));
    addr6.sin6_family = AF_INET6;
    addr6.sin6_port   = htons(kMdnsPort);

    if (bind(fd, reinterpret_cast<struct sockaddr *>(&addr6), sizeof(addr6)) < 0)
    {
        LogCrit("bind() to mDNS port for IPv6 socket failed, errno: %s", strerror(errno));
        error = OT_ERROR_FAILED;
        ExitNow();
    }

    mFd6 = fd;

    LogInfo("Successfully opened IPv6 socket");

exit:
    return error;
}

#ifndef IPV6_ADD_MEMBERSHIP
#ifdef IPV6_JOIN_GROUP
#define IPV6_ADD_MEMBERSHIP IPV6_JOIN_GROUP
#endif
#endif

#ifndef IPV6_DROP_MEMBERSHIP
#ifdef IPV6_LEAVE_GROUP
#define IPV6_DROP_MEMBERSHIP IPV6_LEAVE_GROUP
#endif
#endif

otError MdnsSocket::JoinOrLeaveIp6MulticastGroup(bool aJoin, uint32_t aInfraIfIndex)
{
    struct ipv6_mreq mreq6;

    memset(&mreq6, 0, sizeof(mreq6));
    Ip6Utils::CopyIp6AddressTo(mMulticastIp6Address, &mreq6.ipv6mr_multiaddr);

    mreq6.ipv6mr_interface = static_cast<int>(aInfraIfIndex);

    if (aJoin)
    {
        // Suggested workaround for netif not dropping
        // a previous multicast membership.
        setsockopt(mFd6, IPPROTO_IPV6, IPV6_DROP_MEMBERSHIP, &mreq6, sizeof(mreq6));
    }

    return SetSocketOptionValue(mFd6, IPPROTO_IPV6, aJoin ? IPV6_ADD_MEMBERSHIP : IPV6_DROP_MEMBERSHIP, &mreq6,
                                sizeof(mreq6), "IP6_ADD/DROP_MEMBERSHIP");
}

void MdnsSocket::CloseIp6Socket(void)
{
    if (mFd6 >= 0)
    {
        close(mFd6);
        mFd6 = -1;
    }
}

otError MdnsSocket::SetReuseAddrPortOptions(int aFd)
{
    otError error;

    SuccessOrExit(error = SetSocketOption<int>(aFd, SOL_SOCKET, SO_REUSEADDR, 1, "SO_REUSEADDR"));
#ifndef __linux__
    SuccessOrExit(error = SetSocketOption<int>(aFd, SOL_SOCKET, SO_REUSEPORT, 1, "SO_REUSEPORT"));
#endif

exit:
    return error;
}

otError MdnsSocket::SetSocketOptionValue(int         aFd,
                                         int         aLevel,
                                         int         aOption,
                                         const void *aValue,
                                         uint32_t    aValueLength,
                                         const char *aOptionName)
{
    otError error = OT_ERROR_NONE;

    if (setsockopt(aFd, aLevel, aOption, aValue, aValueLength) != 0)
    {
        error = OT_ERROR_FAILED;
        LogCrit("Failed to setsockopt(%s) - errno: %s", aOptionName, strerror(errno));
    }

    return error;
}

} // namespace Posix
} // namespace ot

#endif // OPENTHREAD_CONFIG_MULTICAST_DNS_ENABLE
