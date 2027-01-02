/*
 *  Copyright (c) 2027, The OpenThread Authors.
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

// `MdnsSocket` runs here on sockets and an address list of this file, so that the test needs neither an interface nor
// the mDNS port of the host.

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#include <openthread/message.h>
#include <openthread/platform/mdns_socket.h>

#include "fake_platform.hpp"
#include "posix/platform/mdns_socket.hpp"

namespace {

constexpr unsigned int kLoopbackIfIndex = 1;
constexpr unsigned int kInfraIfIndex    = 7;
constexpr unsigned int kOtherIfIndex    = 8;

const char *const kIfNames[] = {"lo", "infra0", "other0"};

struct IfAddr
{
    const char *mIfName;
    const char *mAddress;
    const char *mNetmask;
};

// A message as the kernel hands it to the socket.
struct Datagram
{
    const char *mSource;
    const char *mDestination;
    int         mHopLimit;
    int         mIfIndex;
    bool        mHasPktInfo;
    bool        mHasHopLimit;
};

const std::vector<IfAddr> kInitialIfAddrs = {
    {"lo", "127.0.0.1", "255.0.0.0"},
    {"infra0", "192.0.2.2", "255.255.255.128"},
    {"other0", "203.0.113.2", "255.255.255.0"},
    {"infra0", "fe80::2", "ffff:ffff:ffff:ffff::"},
    {"infra0", "2001:db8:1::2", "ffff:ffff:ffff:ffff::"},
};

std::vector<IfAddr> sIfAddrs;
bool                sIsIfAddrsFailing;
bool                sHasNetlinkOverflow;
int                 sNumGetIfAddrs;
int                 sNumSockets;
int                 sFd4;
int                 sFd6;
int                 sNetlinkFd;
int                 sNetlinkFds[2];
Datagram            sDatagram;
int                 sRxCount;
bool                sRxIsUnicast;

bool IsIp6(const char *aAddress) { return strchr(aAddress, ':') != nullptr; }

socklen_t ToSockAddr(const char *aAddress, sockaddr_storage &aSockAddr)
{
    socklen_t length;

    memset(&aSockAddr, 0, sizeof(aSockAddr));

    if (IsIp6(aAddress))
    {
        sockaddr_in6 &addr = reinterpret_cast<sockaddr_in6 &>(aSockAddr);

        addr.sin6_family = AF_INET6;
        addr.sin6_port   = htons(5353);
        length           = sizeof(addr);
        EXPECT_EQ(inet_pton(AF_INET6, aAddress, &addr.sin6_addr), 1);
    }
    else
    {
        sockaddr_in &addr = reinterpret_cast<sockaddr_in &>(aSockAddr);

        addr.sin_family = AF_INET;
        addr.sin_port   = htons(5353);
        length          = sizeof(addr);
        EXPECT_EQ(inet_pton(AF_INET, aAddress, &addr.sin_addr), 1);
    }

    return length;
}

template <typename ValueType>
void AppendControlMessage(msghdr &aMsg, size_t &aLength, int aLevel, int aType, const ValueType &aValue)
{
    cmsghdr *cmsg = reinterpret_cast<cmsghdr *>(static_cast<uint8_t *>(aMsg.msg_control) + aLength);

    cmsg->cmsg_level = aLevel;
    cmsg->cmsg_type  = aType;
    cmsg->cmsg_len   = CMSG_LEN(sizeof(aValue));
    memcpy(CMSG_DATA(cmsg), &aValue, sizeof(aValue));
    aLength += CMSG_SPACE(sizeof(aValue));
}

} // namespace

extern "C" {

int __wrap_socket(int aDomain, int, int)
{
    int  fd      = (aDomain == AF_NETLINK) ? dup(sNetlinkFds[0]) : open("/dev/null", O_RDONLY);
    int &firstFd = (aDomain == AF_NETLINK) ? sNetlinkFd : (aDomain == AF_INET6) ? sFd6 : sFd4;

    sNumSockets++;

    // The sockets for mDNS are the first ones.
    if (firstFd == -1)
    {
        firstFd = fd;
    }

    return fd;
}

int __wrap_bind(int, const sockaddr *, socklen_t) { return 0; }

int __wrap_setsockopt(int, int, int, const void *, socklen_t) { return 0; }

ssize_t __wrap_recvmsg(int aFd, msghdr *aMsg, int)
{
    static const uint8_t kMessage[] = "mDNS message";

    sockaddr_storage destination;
    size_t           controlLength = 0;

    EXPECT_EQ(aFd, IsIp6(sDatagram.mSource) ? sFd6 : sFd4);

    aMsg->msg_namelen = ToSockAddr(sDatagram.mSource, *static_cast<sockaddr_storage *>(aMsg->msg_name));
    ToSockAddr(sDatagram.mDestination, destination);

    if (IsIp6(sDatagram.mDestination))
    {
        in6_pktinfo pktinfo;

        pktinfo.ipi6_addr    = reinterpret_cast<sockaddr_in6 &>(destination).sin6_addr;
        pktinfo.ipi6_ifindex = static_cast<unsigned int>(sDatagram.mIfIndex);

        if (sDatagram.mHasPktInfo)
        {
            AppendControlMessage(*aMsg, controlLength, IPPROTO_IPV6, IPV6_PKTINFO, pktinfo);
        }

        if (sDatagram.mHasHopLimit)
        {
            AppendControlMessage(*aMsg, controlLength, IPPROTO_IPV6, IPV6_HOPLIMIT, sDatagram.mHopLimit);
        }
    }
    else
    {
        in_pktinfo pktinfo;

        memset(&pktinfo, 0, sizeof(pktinfo));
        pktinfo.ipi_addr    = reinterpret_cast<sockaddr_in &>(destination).sin_addr;
        pktinfo.ipi_ifindex = sDatagram.mIfIndex;

        if (sDatagram.mHasPktInfo)
        {
            AppendControlMessage(*aMsg, controlLength, IPPROTO_IP, IP_PKTINFO, pktinfo);
        }

        if (sDatagram.mHasHopLimit)
        {
            AppendControlMessage(*aMsg, controlLength, IPPROTO_IP, IP_TTL, sDatagram.mHopLimit);
        }
    }

    aMsg->msg_controllen = controlLength;
    memcpy(aMsg->msg_iov[0].iov_base, kMessage, sizeof(kMessage));

    return sizeof(kMessage);
}

ssize_t __real_recv(int aFd, void *aBuffer, size_t aLength, int aFlags);

ssize_t __wrap_recv(int aFd, void *aBuffer, size_t aLength, int aFlags)
{
    ssize_t rval = -1;

    if (sHasNetlinkOverflow && (aFd == sNetlinkFd))
    {
        sHasNetlinkOverflow = false;
        errno               = ENOBUFS;
    }
    else
    {
        rval = __real_recv(aFd, aBuffer, aLength, aFlags);
    }

    return rval;
}

int __wrap_getifaddrs(ifaddrs **aIfAddrs)
{
    static std::vector<ifaddrs>          sList;
    static std::vector<sockaddr_storage> sAddresses;
    static std::vector<sockaddr_storage> sNetmasks;

    sNumGetIfAddrs++;

    if (sIsIfAddrsFailing)
    {
        errno = ENOBUFS;
        return -1;
    }

    sList.assign(sIfAddrs.size(), ifaddrs{});
    sAddresses.resize(sIfAddrs.size());
    sNetmasks.resize(sIfAddrs.size());

    for (size_t i = 0; i < sIfAddrs.size(); i++)
    {
        ToSockAddr(sIfAddrs[i].mAddress, sAddresses[i]);
        ToSockAddr(sIfAddrs[i].mNetmask, sNetmasks[i]);

        sList[i].ifa_next    = (i + 1 < sIfAddrs.size()) ? &sList[i + 1] : nullptr;
        sList[i].ifa_name    = const_cast<char *>(sIfAddrs[i].mIfName);
        sList[i].ifa_addr    = reinterpret_cast<sockaddr *>(&sAddresses[i]);
        sList[i].ifa_netmask = reinterpret_cast<sockaddr *>(&sNetmasks[i]);
    }

    *aIfAddrs = sList.data();

    return 0;
}

void __wrap_freeifaddrs(ifaddrs *) {}

unsigned int __wrap_if_nametoindex(const char *aIfName)
{
    return (strcmp(aIfName, kIfNames[0]) == 0)   ? kLoopbackIfIndex
           : (strcmp(aIfName, kIfNames[1]) == 0) ? kInfraIfIndex
                                                 : kOtherIfIndex;
}

char *__wrap_if_indextoname(unsigned int aIfIndex, char *aIfName)
{
    return strcpy(aIfName, kIfNames[(aIfIndex == kLoopbackIfIndex) ? 0 : (aIfIndex == kInfraIfIndex) ? 1 : 2]);
}

void __wrap_otPlatMdnsHandleReceive(otInstance *, otMessage *aMessage, bool aIsUnicast, const otPlatMdnsAddressInfo *)
{
    sRxCount++;
    sRxIsUnicast = aIsUnicast;
    otMessageFree(aMessage);
}

void __wrap_otPlatMdnsHandleHostAddressEvent(otInstance *, const otIp6Address *, bool, uint32_t) {}

void __wrap_otPlatMdnsHandleHostAddressRemoveAll(otInstance *, uint32_t) {}

} // extern "C"

namespace {

enum Result : uint8_t
{
    kDropped,
    kMulticast,
    kUnicast,
};

class MdnsSocketTest : public ::testing::Test
{
protected:
    void SetUp(void) override
    {
        sIfAddrs            = kInitialIfAddrs;
        sIsIfAddrsFailing   = false;
        sHasNetlinkOverflow = false;
        ASSERT_EQ(socketpair(AF_UNIX, SOCK_DGRAM, 0, sNetlinkFds), 0);

        mSocket.Init();
        mSocket.SetUp();
        Enable(kInfraIfIndex);
    }

    void TearDown(void) override
    {
        Disable();
        mSocket.TearDown();
        mSocket.Deinit();
        close(sNetlinkFds[0]);
        close(sNetlinkFds[1]);
    }

    void Enable(unsigned int aIfIndex)
    {
        sFd4       = -1;
        sFd6       = -1;
        sNetlinkFd = -1;
        mIfIndex   = aIfIndex;
        ASSERT_EQ(mSocket.SetListeningEnabled(ot::FakePlatform::CurrentInstance(), /* aEnable */ true, mIfIndex),
                  OT_ERROR_NONE);
    }

    void Disable(void)
    {
        ASSERT_EQ(mSocket.SetListeningEnabled(ot::FakePlatform::CurrentInstance(), /* aEnable */ false, mIfIndex),
                  OT_ERROR_NONE);
    }

    void ProcessReadable(int aFd)
    {
        ot::Posix::Mainloop::Context context;

        FD_ZERO(&context.mReadFdSet);
        FD_ZERO(&context.mWriteFdSet);
        FD_ZERO(&context.mErrorFdSet);
        context.mMaxFd = aFd;
        FD_SET(aFd, &context.mReadFdSet);

        mSocket.Process(context);
    }

    Result Receive(const char *aSource, const char *aDestination, int aHopLimit, unsigned int aIfIndex = kInfraIfIndex)
    {
        return Receive({aSource, aDestination, aHopLimit, static_cast<int>(aIfIndex), /* mHasPktInfo */ true,
                        /* mHasHopLimit */ true});
    }

    Result Receive(const Datagram &aDatagram)
    {
        sDatagram = aDatagram;
        sRxCount  = 0;
        ProcessReadable(IsIp6(aDatagram.mSource) ? sFd6 : sFd4);

        return (sRxCount == 0) ? kDropped : (sRxIsUnicast ? kUnicast : kMulticast);
    }

    void AddIfAddr(const IfAddr &aIfAddr)
    {
        sIfAddrs.push_back(aIfAddr);
        ReportIfAddrChange(RTM_NEWADDR);
    }

    void RemoveLastIfAddr(void)
    {
        sIfAddrs.pop_back();
        ReportIfAddrChange(RTM_DELADDR);
    }

    void ReportIfAddrChange(uint16_t aNetlinkType)
    {
        struct
        {
            nlmsghdr  mHeader;
            ifaddrmsg mIfAddr;
        } message;

        memset(&message, 0, sizeof(message));
        message.mHeader.nlmsg_len  = sizeof(message);
        message.mHeader.nlmsg_type = aNetlinkType;
        message.mIfAddr.ifa_family = AF_INET6;
        message.mIfAddr.ifa_index  = kInfraIfIndex;

        ASSERT_EQ(send(sNetlinkFds[1], &message, sizeof(message), 0), static_cast<ssize_t>(sizeof(message)));
        ProcessReadable(sNetlinkFd);
    }

    ot::FakePlatform       mPlatform;
    ot::Posix::MdnsSocket &mSocket = ot::Posix::MdnsSocket::Get();
    unsigned int           mIfIndex;
};

TEST_F(MdnsSocketTest, MulticastIsFromLocalLinkWhateverItsSource)
{
    EXPECT_EQ(Receive("192.0.2.1", "224.0.0.251", 255), kMulticast);
    EXPECT_EQ(Receive("198.51.100.9", "224.0.0.251", 255), kMulticast);
    EXPECT_EQ(Receive("198.51.100.9", "224.0.0.251", 1), kMulticast);

    EXPECT_EQ(Receive("fe80::1", "ff02::fb", 255), kMulticast);
    EXPECT_EQ(Receive("2001:db8:ffff::9", "ff02::fb", 255), kMulticast);
    EXPECT_EQ(Receive("2001:db8:ffff::9", "ff02::fb", 1), kMulticast);
}

TEST_F(MdnsSocketTest, OtherMulticastGroupsAreDropped)
{
    EXPECT_EQ(Receive("192.0.2.1", "224.0.0.1", 255), kDropped);
    EXPECT_EQ(Receive("192.0.2.1", "239.255.255.250", 255), kDropped);

    EXPECT_EQ(Receive("fe80::1", "ff02::1", 255), kDropped);
    EXPECT_EQ(Receive("fe80::1", "ff05::fb", 255), kDropped);
}

TEST_F(MdnsSocketTest, UnicastFromLocalLinkIsReportedAsUnicast)
{
    EXPECT_EQ(Receive("192.0.2.1", "192.0.2.2", 255), kUnicast);
    EXPECT_EQ(Receive("192.0.2.127", "192.0.2.2", 255), kUnicast);

    EXPECT_EQ(Receive("fe80::1", "fe80::2", 255), kUnicast);
    EXPECT_EQ(Receive("2001:db8:1::1", "2001:db8:1::2", 255), kUnicast);
}

TEST_F(MdnsSocketTest, UnicastFromOtherSubnetIsDropped)
{
    EXPECT_EQ(Receive("198.51.100.9", "192.0.2.2", 255), kDropped);
    EXPECT_EQ(Receive("192.0.2.129", "192.0.2.2", 255), kDropped);
    EXPECT_EQ(Receive("2001:db8:ffff::9", "2001:db8:1::2", 255), kDropped);

    // On-link on another interface of the host.
    EXPECT_EQ(Receive("203.0.113.1", "192.0.2.2", 255), kDropped);
}

TEST_F(MdnsSocketTest, ForwardedUnicastIsDropped)
{
    EXPECT_EQ(Receive("192.0.2.1", "192.0.2.2", 254), kDropped);
    EXPECT_EQ(Receive("2001:db8:1::1", "2001:db8:1::2", 254), kDropped);
    EXPECT_EQ(Receive("198.51.100.9", "192.0.2.2", 254), kDropped);
    EXPECT_EQ(Receive("2001:db8:ffff::9", "2001:db8:1::2", 254), kDropped);
}

TEST_F(MdnsSocketTest, UnicastFromHostItselfIsReported)
{
    EXPECT_EQ(Receive("192.0.2.2", "192.0.2.2", 255), kUnicast);
    EXPECT_EQ(Receive("2001:db8:1::2", "2001:db8:1::2", 255), kUnicast);

    EXPECT_EQ(Receive("192.0.2.2", "192.0.2.2", 64, kLoopbackIfIndex), kUnicast);
    EXPECT_EQ(Receive("2001:db8:1::2", "2001:db8:1::2", 64, kLoopbackIfIndex), kUnicast);
}

TEST_F(MdnsSocketTest, OtherInterfacesAreIgnored)
{
    EXPECT_EQ(Receive("192.0.2.1", "224.0.0.251", 255, kOtherIfIndex), kDropped);
    EXPECT_EQ(Receive("fe80::1", "ff02::fb", 255, kOtherIfIndex), kDropped);
    EXPECT_EQ(Receive("2001:db8:1::1", "2001:db8:1::2", 255, kOtherIfIndex), kDropped);
}

TEST_F(MdnsSocketTest, OnLinkPrefixesFollowInterfaceAddresses)
{
    EXPECT_EQ(Receive("2001:db8:2::1", "2001:db8:1::2", 255), kDropped);

    AddIfAddr({"infra0", "2001:db8:2::2", "ffff:ffff:ffff:ffff::"});
    EXPECT_EQ(Receive("2001:db8:2::1", "2001:db8:1::2", 255), kUnicast);

    RemoveLastIfAddr();
    EXPECT_EQ(Receive("2001:db8:2::1", "2001:db8:1::2", 255), kDropped);
    EXPECT_EQ(Receive("2001:db8:1::1", "2001:db8:1::2", 255), kUnicast);
}

TEST_F(MdnsSocketTest, PrefixStaysOnLinkUntilItsLastAddressIsRemoved)
{
    AddIfAddr({"infra0", "2001:db8:2::2", "ffff:ffff:ffff:ffff::"});
    AddIfAddr({"infra0", "2001:db8:2::3", "ffff:ffff:ffff:ffff::"});
    EXPECT_EQ(Receive("2001:db8:2::1", "2001:db8:1::2", 255), kUnicast);

    RemoveLastIfAddr();
    EXPECT_EQ(Receive("2001:db8:2::1", "2001:db8:1::2", 255), kUnicast);

    RemoveLastIfAddr();
    EXPECT_EQ(Receive("2001:db8:2::1", "2001:db8:1::2", 255), kDropped);
}

TEST_F(MdnsSocketTest, OnLinkPrefixesAreReadAgainAfterNetlinkOverflow)
{
    sIfAddrs.push_back({"infra0", "2001:db8:2::2", "ffff:ffff:ffff:ffff::"});
    sHasNetlinkOverflow = true;
    ProcessReadable(sNetlinkFd);

    EXPECT_EQ(Receive("2001:db8:2::1", "2001:db8:1::2", 255), kUnicast);
}

TEST_F(MdnsSocketTest, EmptyNetmaskPutsNoAddressOnLink)
{
    AddIfAddr({"infra0", "198.51.100.2", "0.0.0.0"});
    AddIfAddr({"infra0", "2001:db8:2::2", "::"});

    EXPECT_EQ(Receive("198.51.100.9", "192.0.2.2", 255), kDropped);
    EXPECT_EQ(Receive("2001:db8:ffff::9", "2001:db8:1::2", 255), kDropped);

    EXPECT_EQ(Receive("192.0.2.1", "192.0.2.2", 255), kUnicast);
    EXPECT_EQ(Receive("2001:db8:1::1", "2001:db8:1::2", 255), kUnicast);
}

TEST_F(MdnsSocketTest, MessageWithoutDestinationAddressIsDropped)
{
    EXPECT_EQ(Receive({"192.0.2.1", "192.0.2.2", 255, kInfraIfIndex, /* mHasPktInfo */ false, true}), kDropped);
    EXPECT_EQ(Receive({"192.0.2.1", "224.0.0.251", 255, kInfraIfIndex, /* mHasPktInfo */ false, true}), kDropped);

    EXPECT_EQ(Receive({"fe80::1", "fe80::2", 255, kInfraIfIndex, /* mHasPktInfo */ false, true}), kDropped);
    EXPECT_EQ(Receive({"fe80::1", "ff02::fb", 255, kInfraIfIndex, /* mHasPktInfo */ false, true}), kDropped);

    // As on a platform that reports the interface in a control message of its own.
    EXPECT_EQ(Receive("fe80::1", "::", 255), kDropped);
}

TEST_F(MdnsSocketTest, UnicastWithoutHopLimitIsDropped)
{
    EXPECT_EQ(Receive({"192.0.2.1", "192.0.2.2", 255, kInfraIfIndex, true, /* mHasHopLimit */ false}), kDropped);
    EXPECT_EQ(Receive({"192.0.2.1", "224.0.0.251", 255, kInfraIfIndex, true, /* mHasHopLimit */ false}), kMulticast);

    EXPECT_EQ(Receive({"fe80::1", "fe80::2", 255, kInfraIfIndex, true, /* mHasHopLimit */ false}), kDropped);
    EXPECT_EQ(Receive({"fe80::1", "ff02::fb", 255, kInfraIfIndex, true, /* mHasHopLimit */ false}), kMulticast);
}

TEST_F(MdnsSocketTest, OnLinkPrefixesAreForgottenWhenDisabled)
{
    Disable();
    sIsIfAddrsFailing = true;
    Enable(kOtherIfIndex);

    EXPECT_EQ(Receive("192.0.2.1", "203.0.113.2", 255, kOtherIfIndex), kDropped);
    EXPECT_EQ(Receive("192.0.2.1", "224.0.0.251", 255, kOtherIfIndex), kMulticast);
}

TEST_F(MdnsSocketTest, AddressesAreReadOnceWhenEnabled)
{
    Disable();
    sNumGetIfAddrs = 0;
    Enable(kInfraIfIndex);

    EXPECT_EQ(sNumGetIfAddrs, 1);
}

TEST_F(MdnsSocketTest, ReceivingOpensNoSocket)
{
    sNumSockets = 0;

    for (int i = 0; i < 2; i++)
    {
        EXPECT_EQ(Receive("198.51.100.9", "192.0.2.2", 255), kDropped);
        EXPECT_EQ(Receive("192.0.2.2", "192.0.2.2", 64, kLoopbackIfIndex), kUnicast);
    }

    EXPECT_EQ(sNumSockets, 0);
}

} // namespace
