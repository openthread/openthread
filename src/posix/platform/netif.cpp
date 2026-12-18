/*
 *  Copyright (c) 2018, The OpenThread Authors.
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
 *   This file implements the platform network on Linux.
 */

#include "openthread-posix-config.h"
#include "platform-posix.h"

#if defined(__APPLE__)

//	NOTE: on mac OS, the utun driver is present on the system and "works" --
//	but in a limited way.  In particular, the mac OS "utun" driver is marked IFF_POINTTOPOINT,
//	and you cannot clear that flag with SIOCSIFFLAGS (it's part of the IFF_CANTCHANGE definition
//	in xnu's net/if.h [but removed from the mac OS SDK net/if.h]).  And unfortunately, mac OS's
//	build of mDNSResponder won't allow for mDNS over an interface marked IFF_POINTTOPOINT
//	(see comments near definition of MulticastInterface in mDNSMacOSX.c for the bogus reasoning).
//
//	There is an alternative.  An open-source tuntap kernel extension is available here:
//
//		<http://tuntaposx.sourceforge.net>
//		<https://sourceforge.net/p/tuntaposx/code/ci/master/tree/>
//
//	and can be installed via homebrew here:
//
//		<https://formulae.brew.sh/cask/tuntap>
//
//	Building from source and installing isn't trivial, and it's
//	not getting easier (https://forums.developer.apple.com/thread/79590).
//
//	If you want mDNS support, then you can't use Apple utun.  I use the non-Apple driver
//	pretty much exclusively, because mDNS is a requirement.

#if !(defined(OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION) &&                         \
      ((OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_UTUN) || \
       (OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_TUN)))
#error "Unexpected tunnel driver selection"
#endif

#endif // defined(__APPLE__)

#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#ifdef __linux__
#include <linux/if_addr.h>
#include <linux/if_addrlabel.h>
#include <linux/if_link.h>
#include <linux/if_tun.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>

#if !OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE && \
    (OPENTHREAD_POSIX_CONFIG_NETIF_LINK_LOCAL_ROUTE_METRIC || OPENTHREAD_POSIX_CONFIG_NETIF_PREFIX_ROUTE_METRIC)
#include <linux/version.h>
#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 18, 0)
#error "Cannot set route metric on kernel < 4.18. " \
    "Consider using OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE "\
    "to install OMR routes with higher priority on kernel < 4.18"
#endif // LINUX_VERSION_CODE >= KERNEL_VERSION(4, 18, 0)
#endif

#endif // __linux__
#include <math.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
#include <netinet/in.h>
#if defined(__APPLE__) || defined(__FreeBSD__)
#include <net/if_var.h>
#endif // defined(__APPLE__) || defined(__FreeBSD__)
#include <net/route.h>
#include <netinet6/in6_var.h>
#if defined(__APPLE__) || defined(__FreeBSD__)
// the prf_ra structure is defined inside another structure (in6_prflags), and C++
//   treats that as out of scope if another structure tries to use it -- this (slightly gross)
//   workaround makes us dependent on our definition remaining in sync (at least the size of it),
//   so we add a compile-time check that will fail if the SDK ever changes
//
// our definition of the struct:
struct prf_ra
{
    u_char onlink : 1;
    u_char autonomous : 1;
    u_char reserved : 6;
} prf_ra;
// object that contains the SDK's version of the structure:
struct in6_prflags compile_time_check_prflags;
// compile time check to make sure they're the same size:
extern int
    compile_time_check_struct_prf_ra[(sizeof(struct prf_ra) == sizeof(compile_time_check_prflags.prf_ra)) ? 1 : -1];
#endif
#include <net/if_dl.h>    // struct sockaddr_dl
#include <netinet6/nd6.h> // ND6_INFINITE_LIFETIME

#ifdef __APPLE__
#if OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_UTUN
#include <net/if_utun.h>
#endif

#if OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_TUN
#include <sys/ioccom.h>
// FIX ME: include the tun_ioctl.h file (challenging, as it's location depends on where the developer puts it)
#define TUNSIFHEAD _IOW('t', 96, int)
#define TUNGIFHEAD _IOR('t', 97, int)
#endif

#include <sys/kern_control.h>
#endif // defined(__APPLE__)

#if defined(__NetBSD__) || defined(__FreeBSD__)
#include <net/if_tun.h>
#endif // defined(__NetBSD__) || defined(__FreeBSD__)

#endif // defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)

#include <openthread/border_router.h>
#include <openthread/border_routing.h>
#include <openthread/icmp6.h>
#include <openthread/instance.h>
#include <openthread/ip6.h>
#include <openthread/logging.h>
#include <openthread/message.h>
#include <openthread/nat64.h>
#include <openthread/netdata.h>
#include <openthread/thread.h>
#include <openthread/platform/border_routing.h>
#include <openthread/platform/misc.h>

#include "ip6_utils.hpp"
#include "logger.hpp"
#include "mainloop.hpp"
#include "resolver.hpp"
#include "utils.hpp"
#include "common/code_utils.hpp"

unsigned int gNetifIndex = 0;
char         gNetifName[IFNAMSIZ];

const char *otSysGetThreadNetifName(void) { return gNetifName; }

unsigned int otSysGetThreadNetifIndex(void) { return gNetifIndex; }

#if OPENTHREAD_CONFIG_PLATFORM_NETIF_ENABLE

#if OPENTHREAD_POSIX_CONFIG_FIREWALL_ENABLE
#include "firewall.hpp"
#endif

using namespace ot::Posix::Ip6Utils;

#ifndef OPENTHREAD_POSIX_TUN_DEVICE

#ifdef __linux__
#define OPENTHREAD_POSIX_TUN_DEVICE "/dev/net/tun"
#elif defined(__NetBSD__) || defined(__FreeBSD__)
#define OPENTHREAD_POSIX_TUN_DEVICE "/dev/tun0"
#elif defined(__APPLE__)
#if OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_UTUN
#define OPENTHREAD_POSIX_TUN_DEVICE // not used - calculated dynamically
#elif OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_TUN
#define OPENTHREAD_POSIX_TUN_DEVICE "/dev/tun0"
#endif
#else
// good luck -- untested platform...
#define OPENTHREAD_POSIX_TUN_DEVICE "/dev/net/tun"
#endif

#endif // OPENTHREAD_POSIX_TUN_DEVICE

#ifdef __linux__
static constexpr uint32_t kDefaultAddrLabel   = 1;
static constexpr uint32_t kMeshLocalAddrLabel = 99;
static constexpr uint8_t  kUlaPrefixLength    = 7;
static const otIp6Address kUlaPrefix          = {
    {{0xfc, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}}};
static uint32_t          sNetlinkSequence = 0; ///< Netlink message sequence.
static otMeshLocalPrefix sLabeledMeshLocalPrefix;
static bool              sIsMeshLocalPrefixLabeled = false;
static bool              sIsUlaPrefixLabeled       = false;
#endif

#if OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE
static constexpr uint32_t kOmrRoutesPriority = OPENTHREAD_POSIX_CONFIG_OMR_ROUTES_PRIORITY;
static constexpr uint8_t  kMaxOmrRoutesNum   = OPENTHREAD_POSIX_CONFIG_MAX_OMR_ROUTES_NUM;
static uint8_t            sAddedOmrRoutesNum = 0;
static otIp6Prefix        sAddedOmrRoutes[kMaxOmrRoutesNum];
#endif

#if OPENTHREAD_POSIX_CONFIG_INSTALL_EXTERNAL_ROUTES_ENABLE
static constexpr uint32_t kExternalRoutePriority  = OPENTHREAD_POSIX_CONFIG_EXTERNAL_ROUTE_PRIORITY;
static constexpr uint8_t  kMaxExternalRoutesNum   = OPENTHREAD_POSIX_CONFIG_MAX_EXTERNAL_ROUTE_NUM;
static uint8_t            sAddedExternalRoutesNum = 0;
static otIp6Prefix        sAddedExternalRoutes[kMaxExternalRoutesNum];
#endif

#if defined(RTM_NEWMADDR) || defined(__NetBSD__)
// on some BSDs (mac OS, FreeBSD), we get RTM_NEWMADDR/RTM_DELMADDR messages, so we don't need to monitor using MLD
// on NetBSD, MLD monitoring simply doesn't work
#define OPENTHREAD_POSIX_USE_MLD_MONITOR 0
#else
// on some platforms (Linux, but others might be made to work), we do not get information about multicast
// group joining via AF_NETLINK or AF_ROUTE sockets.  on those platform, we must listen for IPv6 ICMP
// MLDv2 messages to know when multicast memberships change
// 		https://stackoverflow.com/questions/37346289/using-netlink-is-it-possible-to-listen-whenever-multicast-group-membership-is-ch
#define OPENTHREAD_POSIX_USE_MLD_MONITOR 1
#endif // defined(RTM_NEWMADDR) || defined(__NetBSD__)

// some platforms (like NetBSD) do not have RTM_NEWMADDR/RTM_DELMADDR messages, and they ALSO lack
// working MLDv2 support.  for those platforms, we must tell the OpenThread interface to
// pass ALL multicast packets up; the kernel's IPv6 will filter and drop those that have no listeners
#define OPENTHREAD_POSIX_MULTICAST_PROMISCUOUS_REQUIRED 0
#if !OPENTHREAD_POSIX_USE_MLD_MONITOR
#if defined(__NetBSD__)
#undef OPENTHREAD_POSIX_MULTICAST_PROMISCUOUS_REQUIRED
#define OPENTHREAD_POSIX_MULTICAST_PROMISCUOUS_REQUIRED 1
#endif
#endif

#if defined(__NetBSD__) || defined(__FreeBSD__)
static otError destroyTunnel(void);
#endif

static int sTunFd     = -1; ///< Used to exchange IPv6 packets.
static int sIpFd      = -1; ///< Used to manage IPv6 stack on Thread interface.
static int sNetlinkFd = -1; ///< Used to receive netlink events.
#if OPENTHREAD_POSIX_USE_MLD_MONITOR
static int sMLDMonitorFd = -1; ///< Used to receive MLD events.
#endif
#if OPENTHREAD_POSIX_USE_MLD_MONITOR
// ff02::16
static const otIp6Address kMLDv2MulticastAddress = {
    {{0xff, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x16}}};

OT_TOOL_PACKED_BEGIN
struct MLDv2Header
{
    uint8_t  mType;
    uint8_t  _rsv0;
    uint16_t mChecksum;
    uint16_t _rsv1;
    uint16_t mNumRecords;
} OT_TOOL_PACKED_END;

OT_TOOL_PACKED_BEGIN
struct MLDv2Record
{
    uint8_t         mRecordType;
    uint8_t         mAuxDataLen;
    uint16_t        mNumSources;
    struct in6_addr mMulticastAddress;
} OT_TOOL_PACKED_END;

enum
{
    kICMPv6MLDv2Type                      = 143,
    kICMPv6MLDv2RecordChangeToExcludeType = 3,
    kICMPv6MLDv2RecordChangeToIncludeType = 4,
};
#endif

static constexpr size_t kMaxIp6Size = OPENTHREAD_CONFIG_IP6_MAX_DATAGRAM_LENGTH;
#if defined(RTM_NEWLINK) && defined(RTM_DELLINK)
static bool sIsSyncingState = false;
#endif
#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
static bool sIsHostNetifUp     = false; ///< The host's link state as last seen, to act on changes only.
static bool sIsSyncingFromHost = false; ///< OpenThread's IPv6 is being enabled or disabled after the host's link state.
#endif

#if defined(__APPLE__) || defined(__FreeBSD__)
// Joining an interface-local or link-local multicast group fails with EINVAL until IPv6 is attached to the
// interface, as the kernel takes the scope zone of such a group from the interface's IPv6 data. A tun interface
// gets IPv6 attached by its first `SIOCAIFADDR_IN6`, which `UpdateUnicast()` issues only after the stack has
// subscribed `ff02::1`. Such joins are deferred until then: once IPv6 is attached, every such group the stack is
// subscribed to is joined from `otIp6GetMulticastAddresses()`, so no list of deferred joins is kept that could fill up.
static bool sIsIp6Attached = false;
#endif

#define OPENTHREAD_POSIX_LOG_TUN_PACKETS 0

static const char kLogModuleName[] = "Netif";

static void LogCrit(const char *aFormat, ...) OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(1, 2);
static void LogWarn(const char *aFormat, ...) OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(1, 2);
static void LogNote(const char *aFormat, ...) OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(1, 2);
static void LogInfo(const char *aFormat, ...) OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(1, 2);
static void LogDebg(const char *aFormat, ...) OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(1, 2);

static void LogCrit(const char *aFormat, ...)
{
    va_list args;

    va_start(args, aFormat);
    otLogPlatArgs(OT_LOG_LEVEL_CRIT, kLogModuleName, aFormat, args);
    va_end(args);
}

static void LogWarn(const char *aFormat, ...)
{
    va_list args;

    va_start(args, aFormat);
    otLogPlatArgs(OT_LOG_LEVEL_WARN, kLogModuleName, aFormat, args);
    va_end(args);
}

static void LogNote(const char *aFormat, ...)
{
    va_list args;

    va_start(args, aFormat);
    otLogPlatArgs(OT_LOG_LEVEL_NOTE, kLogModuleName, aFormat, args);
    va_end(args);
}

static void LogInfo(const char *aFormat, ...)
{
    va_list args;

    va_start(args, aFormat);
    otLogPlatArgs(OT_LOG_LEVEL_INFO, kLogModuleName, aFormat, args);
    va_end(args);
}

static void LogDebg(const char *aFormat, ...)
{
    va_list args;

    va_start(args, aFormat);
    otLogPlatArgs(OT_LOG_LEVEL_DEBG, kLogModuleName, aFormat, args);
    va_end(args);
}

#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)

static const uint8_t kAllOnes[] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

#define BITS_PER_BYTE 8
#define MAX_PREFIX_LENGTH (OT_IP6_ADDRESS_SIZE * BITS_PER_BYTE)

static void CopyBits(uint8_t *aDst, const uint8_t *aSrc, uint8_t aNumBits)
{
    // Copies `aNumBits` from `aSrc` into `aDst` handling
    // the case where `aNumBits` may not be a multiple of 8.
    // Leaves the remaining bits beyond `aNumBits` in `aDst`
    // unchanged.

    uint8_t numBytes  = aNumBits / BITS_PER_BYTE;
    uint8_t extraBits = aNumBits % BITS_PER_BYTE;

    memcpy(aDst, aSrc, numBytes);

    if (extraBits > 0)
    {
        uint8_t mask = ((0x80 >> (extraBits - 1)) - 1);

        aDst[numBytes] &= mask;
        aDst[numBytes] |= (aSrc[numBytes] & ~mask);
    }
}

static void InitNetaskWithPrefixLength(struct in6_addr *address, uint8_t prefixLen)
{
    otIp6Address addr;

    if (prefixLen > MAX_PREFIX_LENGTH)
    {
        prefixLen = MAX_PREFIX_LENGTH;
    }

    memset(&addr, 0, sizeof(otIp6Address));
    CopyBits(addr.mFields.m8, kAllOnes, prefixLen);
    CopyIp6AddressTo(addr, address);
}

static uint8_t NetmaskToPrefixLength(const struct sockaddr_in6 *netmask)
{
    return otIp6PrefixMatch(reinterpret_cast<const otIp6Address *>(netmask->sin6_addr.s6_addr),
                            reinterpret_cast<const otIp6Address *>(kAllOnes));
}

#endif // defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)

#ifdef __linux__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-align"

static struct rtattr *AddRtAttr(struct nlmsghdr *aHeader,
                                uint32_t         aMaxLen,
                                uint8_t          aType,
                                const void      *aData,
                                uint8_t          aLen)
{
    uint8_t        len = RTA_LENGTH(aLen);
    struct rtattr *rta;

    assert(NLMSG_ALIGN(aHeader->nlmsg_len) + RTA_ALIGN(len) <= aMaxLen);
    OT_UNUSED_VARIABLE(aMaxLen);

    rta           = (struct rtattr *)((char *)(aHeader) + NLMSG_ALIGN((aHeader)->nlmsg_len));
    rta->rta_type = aType;
    rta->rta_len  = len;
    if (aLen)
    {
        memcpy(RTA_DATA(rta), aData, aLen);
    }
    aHeader->nlmsg_len = NLMSG_ALIGN(aHeader->nlmsg_len) + RTA_ALIGN(len);

    return rta;
}

void AddRtAttrUint32(struct nlmsghdr *aHeader, uint32_t aMaxLen, uint8_t aType, uint32_t aData)
{
    AddRtAttr(aHeader, aMaxLen, aType, &aData, sizeof(aData));
}

struct PendingNetlinkTxQueue
{
    static constexpr size_t kMaxBufferSize = 512;
    static constexpr size_t kMaxEntries    = 16;

    struct Entry
    {
        uint16_t mLength;
        alignas(struct nlmsghdr) uint8_t mBuffer[kMaxBufferSize];
    };

    bool IsEmpty(void) const { return mCount == 0; }
    bool IsFull(void) const { return mCount == kMaxEntries; }

    void Clear(void)
    {
        mHead  = 0;
        mCount = 0;
    }

    const Entry &Front(void) const { return mEntries[mHead]; }

    void PopFront(void)
    {
        mHead = (mHead + 1) % kMaxEntries;
        mCount--;
    }

    void PushBack(const void *aBuffer, size_t aLength)
    {
        Entry &entry = mEntries[(mHead + mCount) % kMaxEntries];

        memcpy(entry.mBuffer, aBuffer, aLength);
        entry.mLength = static_cast<uint16_t>(aLength);
        mCount++;
    }

    Entry  mEntries[kMaxEntries];
    size_t mHead  = 0;
    size_t mCount = 0;
};

static PendingNetlinkTxQueue sPendingNetlinkTxQueue;

static void ProcessPendingNetlinkTx(void)
{
    VerifyOrExit(sNetlinkFd >= 0);

    while (!sPendingNetlinkTxQueue.IsEmpty())
    {
        const PendingNetlinkTxQueue::Entry &entry = sPendingNetlinkTxQueue.Front();
        ssize_t                             rval;

        do
        {
            rval = send(sNetlinkFd, entry.mBuffer, entry.mLength, 0);
        } while (rval < 0 && errno == EINTR);

        if (rval < 0)
        {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                ExitNow();
            }

            uint32_t seq = 0;

            if (entry.mLength >= sizeof(struct nlmsghdr))
            {
                seq = reinterpret_cast<const struct nlmsghdr *>(entry.mBuffer)->nlmsg_seq;
            }

            LogWarn("Failed to send queued netlink message#%u: %s", seq, strerror(errno));
        }

        sPendingNetlinkTxQueue.PopFront();
    }

exit:
    return;
}

static otError SendNetlinkMessage(const void *aBuffer, size_t aLength)
{
    otError error = OT_ERROR_NONE;

    VerifyOrExit(sNetlinkFd >= 0, error = OT_ERROR_INVALID_STATE);
    VerifyOrExit(aLength <= PendingNetlinkTxQueue::kMaxBufferSize, error = OT_ERROR_INVALID_ARGS);

    ProcessPendingNetlinkTx();

    if (sPendingNetlinkTxQueue.IsEmpty())
    {
        ssize_t rval;

        do
        {
            rval = send(sNetlinkFd, aBuffer, aLength, 0);
        } while (rval < 0 && errno == EINTR);

        if (rval >= 0)
        {
            ExitNow();
        }

        if (errno != EAGAIN && errno != EWOULDBLOCK)
        {
            ExitNow(error = OT_ERROR_FAILED);
        }
    }

    VerifyOrExit(!sPendingNetlinkTxQueue.IsFull(), error = OT_ERROR_BUSY);

    sPendingNetlinkTxQueue.PushBack(aBuffer, aLength);

exit:
    return error;
}

struct PendingNetlinkRequest
{
    static constexpr size_t kMaxPayloadLen = 512;

    PendingNetlinkRequest *mNext;
    bool                   mInUse;
    uint32_t               mSeq;
    uint16_t               mType;
    uint8_t                mRetryCount;
    otIp6Address           mAddress;
    uint8_t                mPrefixLength;
    uint16_t               mPayloadLen;
    alignas(struct nlmsghdr) uint8_t mPayload[kMaxPayloadLen];
};

static constexpr size_t       kMaxPendingNetlinkRequests = 16;
static constexpr uint8_t      kMaxNetlinkRequestRetries  = 3;
static PendingNetlinkRequest  sPendingNetlinkRequests[kMaxPendingNetlinkRequests];
static PendingNetlinkRequest *sPendingNetlinkRequestsHead = nullptr;

static void PushPendingNetlinkRequest(PendingNetlinkRequest &aRequest)
{
    aRequest.mInUse             = true;
    aRequest.mNext              = sPendingNetlinkRequestsHead;
    sPendingNetlinkRequestsHead = &aRequest;
}

static void ClearPendingNetlinkRequests(void)
{
    sPendingNetlinkRequestsHead = nullptr;

    for (PendingNetlinkRequest &entry : sPendingNetlinkRequests)
    {
        entry.mInUse = false;
        entry.mNext  = nullptr;
    }
}

static void RecordPendingNetlinkRequest(uint32_t            aSeq,
                                        uint16_t            aType,
                                        const void         *aPayload,
                                        size_t              aPayloadLen,
                                        const otIp6Address *aAddress      = nullptr,
                                        uint8_t             aPrefixLength = 0)
{
    PendingNetlinkRequest *entry = nullptr;

    for (PendingNetlinkRequest &candidate : sPendingNetlinkRequests)
    {
        if (!candidate.mInUse)
        {
            entry = &candidate;
            break;
        }
    }

    if (entry == nullptr)
    {
        PendingNetlinkRequest **prev = &sPendingNetlinkRequestsHead;

        while ((*prev)->mNext != nullptr)
        {
            prev = &(*prev)->mNext;
        }

        entry = *prev;
        *prev = nullptr;
        LogWarn("Pending netlink request queue full, evicting request#%u", entry->mSeq);
    }

    memset(entry, 0, sizeof(*entry));

    entry->mSeq          = aSeq;
    entry->mType         = aType;
    entry->mRetryCount   = 0;
    entry->mPrefixLength = aPrefixLength;
    if (aAddress != nullptr)
    {
        entry->mAddress = *aAddress;
    }

    if (aPayloadLen <= sizeof(entry->mPayload))
    {
        entry->mPayloadLen = static_cast<uint16_t>(aPayloadLen);
        memcpy(entry->mPayload, aPayload, aPayloadLen);
    }
    else
    {
        LogWarn("Netlink request payload too large to record (%zu bytes)", aPayloadLen);
    }

    PushPendingNetlinkRequest(*entry);
}

static PendingNetlinkRequest *RemovePendingNetlinkRequest(uint32_t aSeq)
{
    PendingNetlinkRequest *removed = nullptr;

    for (PendingNetlinkRequest **prev = &sPendingNetlinkRequestsHead; *prev != nullptr; prev = &(*prev)->mNext)
    {
        if ((*prev)->mSeq == aSeq)
        {
            removed         = *prev;
            *prev           = removed->mNext;
            removed->mNext  = nullptr;
            removed->mInUse = false;
            break;
        }
    }

    return removed;
}

#if OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE
static bool IsOmrAddress(otInstance *aInstance, const otIp6AddressInfo &aAddressInfo)
{
    otIp6Prefix addressPrefix{*aAddressInfo.mAddress, aAddressInfo.mPrefixLength};

    return otNetDataContainsOmrPrefix(aInstance, &addressPrefix);
}
#endif

struct PendingRemoveAddress
{
    bool Matches(const otIp6AddressInfo &aAddressInfo) const
    {
        return (mPrefixLength == aAddressInfo.mPrefixLength) &&
               (memcmp(&mAddress, aAddressInfo.mAddress, sizeof(otIp6Address)) == 0);
    }

    otIp6Address mAddress;
    uint8_t      mPrefixLength;
    uint8_t      mScope;
};

static constexpr size_t     kMaxPendingRemoveAddrs = 4;
static PendingRemoveAddress sPendingRemoveAddrs[kMaxPendingRemoveAddrs];
static size_t               sPendingRemoveAddrsCount = 0;

static otError SendDeleteAddress(const PendingRemoveAddress &aAddress)
{
    otError error;
    struct
    {
        struct nlmsghdr  nh;
        struct ifaddrmsg ifa;
        char             buf[512];
    } req;

    memset(&req, 0, sizeof(req));

    req.nh.nlmsg_len   = NLMSG_LENGTH(sizeof(struct ifaddrmsg));
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
    req.nh.nlmsg_type  = RTM_DELADDR;
    req.nh.nlmsg_pid   = 0;
    req.nh.nlmsg_seq   = ++sNetlinkSequence;

    req.ifa.ifa_family    = AF_INET6;
    req.ifa.ifa_prefixlen = aAddress.mPrefixLength;
    req.ifa.ifa_flags     = IFA_F_NODAD;
    req.ifa.ifa_scope     = aAddress.mScope;
    req.ifa.ifa_index     = gNetifIndex;

    AddRtAttr(&req.nh, sizeof(req), IFA_LOCAL, &aAddress.mAddress, sizeof(aAddress.mAddress));

    // Route through `SendNetlinkMessage()` (rather than a raw `send()`) so that this delete is
    // ordered against any add/replace for the same address still sitting in the pending netlink
    // TX queue (e.g., due to a prior `EAGAIN`), instead of racing ahead of it.
    error = SendNetlinkMessage(&req, req.nh.nlmsg_len);

    if (error == OT_ERROR_NONE)
    {
        LogInfo("Sent request#%u to remove %s/%u", sNetlinkSequence, Ip6AddressString(&aAddress.mAddress).AsCString(),
                aAddress.mPrefixLength);
        RecordPendingNetlinkRequest(sNetlinkSequence, req.nh.nlmsg_type, &req, req.nh.nlmsg_len, &aAddress.mAddress,
                                    aAddress.mPrefixLength);
    }
    else
    {
        LogWarn("Failed to send request#%u to remove %s/%u: %s", sNetlinkSequence,
                Ip6AddressString(&aAddress.mAddress).AsCString(), aAddress.mPrefixLength, otThreadErrorToString(error));
    }

    return error;
}

static void FlushPendingRemoveAddresses(void)
{
    size_t remaining = 0;

    for (size_t i = 0; i < sPendingRemoveAddrsCount; i++)
    {
        // `OT_ERROR_BUSY` (the pending netlink TX queue is full) is the only retryable outcome.
        // Once hit, stop attempting later entries and instead keep this one and all subsequent
        // entries pending for the next flush, so that a later removal can't end up queued ahead
        // of this one once space frees up. Any other outcome (sent, or a non-retryable failure
        // such as the netlink socket being unavailable) consumes the entry.
        if (SendDeleteAddress(sPendingRemoveAddrs[i]) == OT_ERROR_BUSY)
        {
            for (; i < sPendingRemoveAddrsCount; i++)
            {
                sPendingRemoveAddrs[remaining++] = sPendingRemoveAddrs[i];
            }
            break;
        }
    }

    sPendingRemoveAddrsCount = remaining;
}

static void UpdateUnicastLinux(otInstance *aInstance, const otIp6AddressInfo &aAddressInfo, bool aIsAdded)
{
    OT_UNUSED_VARIABLE(aInstance);

    static constexpr uint8_t kLinkLocalScope = 2;
    struct
    {
        struct nlmsghdr  nh;
        struct ifaddrmsg ifa;
        char             buf[512];
    } req;

    if (!aIsAdded)
    {
        // Defer deletion to give an immediate address property update (e.g., preferred status
        // change) a chance to update the address in-place using NLM_F_REPLACE without route churn.
        for (size_t i = 0; i < sPendingRemoveAddrsCount; i++)
        {
            if (sPendingRemoveAddrs[i].Matches(aAddressInfo))
            {
                ExitNow();
            }
        }

        if (sPendingRemoveAddrsCount == kMaxPendingRemoveAddrs)
        {
            IgnoreError(SendDeleteAddress(sPendingRemoveAddrs[0]));
            for (size_t i = 1; i < sPendingRemoveAddrsCount; i++)
            {
                sPendingRemoveAddrs[i - 1] = sPendingRemoveAddrs[i];
            }
            sPendingRemoveAddrsCount--;
        }

        sPendingRemoveAddrs[sPendingRemoveAddrsCount].mAddress      = *aAddressInfo.mAddress;
        sPendingRemoveAddrs[sPendingRemoveAddrsCount].mPrefixLength = aAddressInfo.mPrefixLength;
        sPendingRemoveAddrs[sPendingRemoveAddrsCount].mScope        = aAddressInfo.mScope;
        sPendingRemoveAddrsCount++;

        ExitNow();
    }

    // Check if this address was queued for pending removal and cancel it to update in-place.
    for (size_t i = 0; i < sPendingRemoveAddrsCount; i++)
    {
        if (sPendingRemoveAddrs[i].Matches(aAddressInfo))
        {
            for (size_t j = i + 1; j < sPendingRemoveAddrsCount; j++)
            {
                sPendingRemoveAddrs[j - 1] = sPendingRemoveAddrs[j];
            }
            sPendingRemoveAddrsCount--;
            break;
        }
    }

    memset(&req, 0, sizeof(req));

    req.nh.nlmsg_len   = NLMSG_LENGTH(sizeof(struct ifaddrmsg));
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_REPLACE;
    req.nh.nlmsg_type  = RTM_NEWADDR;
    req.nh.nlmsg_pid   = 0;
    req.nh.nlmsg_seq   = ++sNetlinkSequence;

    req.ifa.ifa_family    = AF_INET6;
    req.ifa.ifa_prefixlen = aAddressInfo.mPrefixLength;
    req.ifa.ifa_flags     = IFA_F_NODAD;
    req.ifa.ifa_scope     = aAddressInfo.mScope;
    req.ifa.ifa_index     = gNetifIndex;

    AddRtAttr(&req.nh, sizeof(req), IFA_LOCAL, aAddressInfo.mAddress, sizeof(*aAddressInfo.mAddress));

    {
        struct ifa_cacheinfo cacheinfo;

        memset(&cacheinfo, 0, sizeof(cacheinfo));
        cacheinfo.ifa_valid = UINT32_MAX;
        cacheinfo.ifa_prefered =
            (aAddressInfo.mPreferred && aAddressInfo.mScope != kLinkLocalScope && !aAddressInfo.mIsLocator) ? UINT32_MAX
                                                                                                            : 0;

        AddRtAttr(&req.nh, sizeof(req), IFA_CACHEINFO, &cacheinfo, sizeof(cacheinfo));
    }

#if OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE
    if (IsOmrAddress(aInstance, aAddressInfo))
    {
        // Remove prefix route for OMR address if `OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE` is enabled to
        // avoid having two routes.
        AddRtAttrUint32(&req.nh, sizeof(req), IFA_FLAGS, IFA_F_NOPREFIXROUTE);
    }
    else
#endif
    {
        uint32_t route_metric = 0;
        OT_UNUSED_VARIABLE(route_metric);

        if (aAddressInfo.mScope == kLinkLocalScope)
        {
            route_metric = OPENTHREAD_POSIX_CONFIG_NETIF_LINK_LOCAL_ROUTE_METRIC;
        }
        else if (aAddressInfo.mScope > kLinkLocalScope)
        {
            route_metric = OPENTHREAD_POSIX_CONFIG_NETIF_PREFIX_ROUTE_METRIC;
        }

#if OPENTHREAD_POSIX_CONFIG_NETIF_LINK_LOCAL_ROUTE_METRIC || OPENTHREAD_POSIX_CONFIG_NETIF_PREFIX_ROUTE_METRIC
        if (route_metric > 0)
        {
            AddRtAttrUint32(&req.nh, sizeof(req), IFA_RT_PRIORITY, route_metric);
        }
#endif
    }

    if (SendNetlinkMessage(&req, req.nh.nlmsg_len) == OT_ERROR_NONE)
    {
        LogInfo("Sent request#%u to add/replace %s/%u", sNetlinkSequence,
                Ip6AddressString(aAddressInfo.mAddress).AsCString(), aAddressInfo.mPrefixLength);
        RecordPendingNetlinkRequest(sNetlinkSequence, req.nh.nlmsg_type, &req, req.nh.nlmsg_len, aAddressInfo.mAddress,
                                    aAddressInfo.mPrefixLength);
    }
    else
    {
        LogWarn("Failed to send request#%u to add/replace %s/%u", sNetlinkSequence,
                Ip6AddressString(aAddressInfo.mAddress).AsCString(), aAddressInfo.mPrefixLength);
    }

exit:
    return;
}

#pragma GCC diagnostic pop
#endif // __linux__

#if defined(__APPLE__) || defined(__FreeBSD__)
static bool IsLinkOrNodeLocalMulticast(const struct in6_addr &aAddress)
{
    return IN6_IS_ADDR_MC_LINKLOCAL(&aAddress) || IN6_IS_ADDR_MC_NODELOCAL(&aAddress);
}

static void JoinDeferredGroups(void)
{
    for (const otNetifMulticastAddress *addr = otIp6GetMulticastAddresses(gInstance); addr != nullptr;
         addr                                = addr->mNext)
    {
        struct ipv6_mreq mreq;

        memcpy(&mreq.ipv6mr_multiaddr, &addr->mAddress, sizeof(mreq.ipv6mr_multiaddr));
        mreq.ipv6mr_interface = gNetifIndex;

        // Only Thread-origin groups are joined by `UpdateMulticast()`, and only scoped ones could have been deferred.
        if ((addr->mAddressOrigin != OT_ADDRESS_ORIGIN_THREAD) || !IsLinkOrNodeLocalMulticast(mreq.ipv6mr_multiaddr))
        {
            continue;
        }

        // EADDRINUSE: the socket is a member of the group already.
        if ((setsockopt(sIpFd, IPPROTO_IPV6, IPV6_JOIN_GROUP, &mreq, sizeof(mreq)) != 0))
        {
            if (errno == EADDRINUSE)
            {
                continue;
            }

            LogWarn("IPV6_JOIN_GROUP failure (%d) for deferred multicast address %s", errno,
                    Ip6AddressString(&addr->mAddress).AsCString());
            DieNow(OT_EXIT_FAILURE);
        }

        LogInfo("Added multicast address %s", Ip6AddressString(&addr->mAddress).AsCString());
    }
}

static void HandleIp6Attached(void)
{
    VerifyOrExit(!sIsIp6Attached);

    // IPv6 is attached to the interface now, so the joins that had to wait can proceed (see `sIsIp6Attached`).
    sIsIp6Attached = true;
    JoinDeferredGroups();

exit:
    return;
}
#endif // defined(__APPLE__) || defined(__FreeBSD__)

// Reads the interface's flags from the host into `aIfr`, which is then ready for `SIOCSIFFLAGS`.
static bool ReadHostNetifFlags(struct ifreq &aIfr)
{
    memset(&aIfr, 0, sizeof(aIfr));
    strncpy(aIfr.ifr_name, gNetifName, sizeof(aIfr.ifr_name));

    return ioctl(sIpFd, SIOCGIFFLAGS, &aIfr) == 0;
}

#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
// A BSD tun comes up when an address is added to it: the driver's SIOCSIFADDR handler sets IFF_UP and
// the kernel sends RTM_IFINFO. Called after an address was added, this puts the interface back down
// when OpenThread's IPv6 is disabled and the host has not set it up, so that the kernel's change is
// not read as the host's.
static void KeepHostNetifDown(otInstance *aInstance)
{
    struct ifreq ifr;

    VerifyOrExit(!sIsHostNetifUp && !otIp6IsEnabled(aInstance));
    VerifyOrExit(ReadHostNetifFlags(ifr) && ((ifr.ifr_flags & IFF_UP) != 0));

    ifr.ifr_flags = ifr.ifr_flags & ~IFF_UP;

    if (ioctl(sIpFd, SIOCSIFFLAGS, &ifr) != 0)
    {
        LogWarn("Failed to keep the interface down: %s", strerror(errno));
    }

exit:
    return;
}
#endif

static void UpdateUnicast(otInstance *aInstance, const otIp6AddressInfo &aAddressInfo, bool aIsAdded)
{
    OT_UNUSED_VARIABLE(aInstance);

    assert(gInstance == aInstance);
    assert(sIpFd >= 0);

#ifdef __linux__
    UpdateUnicastLinux(aInstance, aAddressInfo, aIsAdded);
#elif defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
    {
        int                 rval;
        struct in6_aliasreq ifr6;

        memset(&ifr6, 0, sizeof(ifr6));
        strlcpy(ifr6.ifra_name, gNetifName, sizeof(ifr6.ifra_name));
        ifr6.ifra_addr.sin6_family = AF_INET6;
        ifr6.ifra_addr.sin6_len    = sizeof(ifr6.ifra_addr);
        memcpy(&ifr6.ifra_addr.sin6_addr, aAddressInfo.mAddress, sizeof(struct in6_addr));
        ifr6.ifra_prefixmask.sin6_family = AF_INET6;
        ifr6.ifra_prefixmask.sin6_len    = sizeof(ifr6.ifra_prefixmask);
        InitNetaskWithPrefixLength(&ifr6.ifra_prefixmask.sin6_addr, aAddressInfo.mPrefixLength);
        ifr6.ifra_lifetime.ia6t_vltime = ND6_INFINITE_LIFETIME;
        ifr6.ifra_lifetime.ia6t_pltime =
            (aAddressInfo.mPreferred && !aAddressInfo.mMeshLocal) ? ND6_INFINITE_LIFETIME : 0;

        rval = ioctl(sIpFd, aIsAdded ? SIOCAIFADDR_IN6 : SIOCDIFADDR_IN6, &ifr6);
        if ((rval != 0) && (errno != EALREADY))
        {
            LogWarn("Failed to %s %s/%u: %s", (aIsAdded ? "add" : "remove"),
                    Ip6AddressString(aAddressInfo.mAddress).AsCString(), aAddressInfo.mPrefixLength, strerror(errno));
        }
        else
        {
            if (rval == 0)
            {
                LogInfo("%s %s/%u", (aIsAdded ? "Added" : "Removed"),
                        Ip6AddressString(aAddressInfo.mAddress).AsCString(), aAddressInfo.mPrefixLength);
            }

            if (aIsAdded)
            {
                KeepHostNetifDown(aInstance);
#if defined(__APPLE__) || defined(__FreeBSD__)
                // The address is on the interface, added now or present already (EALREADY), so IPv6 is attached.
                HandleIp6Attached();
#endif
            }
        }
    }
#endif
}

static void UpdateMulticast(otInstance *aInstance, const otIp6Address &aAddress, bool aIsAdded)
{
    OT_UNUSED_VARIABLE(aInstance);

    struct ipv6_mreq mreq;
    otError          error = OT_ERROR_NONE;
    int              err;
#if defined(__APPLE__) || defined(__FreeBSD__)
    bool isScopedGroup = false;
#endif

    assert(gInstance == aInstance);

    VerifyOrExit(sIpFd >= 0);

    memcpy(&mreq.ipv6mr_multiaddr, &aAddress, sizeof(mreq.ipv6mr_multiaddr));
    mreq.ipv6mr_interface = gNetifIndex;

#if defined(__APPLE__) || defined(__FreeBSD__)
    isScopedGroup = IsLinkOrNodeLocalMulticast(mreq.ipv6mr_multiaddr);

    if (!aIsAdded && !sIsIp6Attached && isScopedGroup)
    {
        // A join of such a group succeeds only once IPv6 is attached, so the join was deferred and never reached the
        // kernel: there is no membership to leave, and the group is no longer subscribed when IPv6 gets attached.
        LogInfo("Dropped deferred join of multicast address %s", Ip6AddressString(&aAddress).AsCString());
        ExitNow();
    }
#endif

    err = setsockopt(sIpFd, IPPROTO_IPV6, (aIsAdded ? IPV6_JOIN_GROUP : IPV6_LEAVE_GROUP), &mreq, sizeof(mreq));

#if defined(__APPLE__) || defined(__FreeBSD__)
    if ((err != 0) && aIsAdded && isScopedGroup)
    {
        if ((errno == EINVAL) && !sIsIp6Attached)
        {
            // The kernel cannot scope the group before IPv6 is attached to the interface, which the first unicast
            // address will do (see `sIsIp6Attached`).
            LogInfo("Deferred join of multicast address %s until IPv6 is attached to %s",
                    Ip6AddressString(&aAddress).AsCString(), gNetifName);
            ExitNow();
        }

        if (errno == EADDRINUSE)
        {
            // `JoinDeferredGroups()` joined the group already, ahead of this notification.
            ExitNow();
        }
    }
#endif

    if (err != 0)
    {
        LogWarn("%s failure (%d)", aIsAdded ? "IPV6_JOIN_GROUP" : "IPV6_LEAVE_GROUP", errno);
        error = OT_ERROR_FAILED;
        ExitNow();
    }

#if defined(__APPLE__) || defined(__FreeBSD__)
    if (aIsAdded && isScopedGroup)
    {
        // The kernel scoped the group to the interface, which needs IPv6 attached: a recycled utun or a BSD tun
        // has it before the first unicast address.
        HandleIp6Attached();
    }
#endif

    LogInfo("%s multicast address %s", aIsAdded ? "Added" : "Removed", Ip6AddressString(&aAddress).AsCString());

exit:
    SuccessOrDie(error);
}

static void SetLinkState(otInstance *aInstance, bool aState)
{
    OT_UNUSED_VARIABLE(aInstance);

    otError      error = OT_ERROR_NONE;
    struct ifreq ifr;
    bool         ifState = false;

    assert(gInstance == aInstance);

    VerifyOrExit(sIpFd >= 0);
    VerifyOrExit(ReadHostNetifFlags(ifr), perror("ioctl"); error = OT_ERROR_FAILED);

    ifState = ((ifr.ifr_flags & IFF_UP) == IFF_UP) ? true : false;

    LogNote("Changing interface state to %s%s.", aState ? "up" : "down",
            (ifState == aState) ? " (already done, ignoring)" : "");

    if (ifState != aState)
    {
        ifr.ifr_flags = aState ? (ifr.ifr_flags | IFF_UP) : (ifr.ifr_flags & ~IFF_UP);
        VerifyOrExit(ioctl(sIpFd, SIOCSIFFLAGS, &ifr) == 0, perror("ioctl"); error = OT_ERROR_FAILED);
#if defined(RTM_NEWLINK) && defined(RTM_DELLINK)
        // wait for RTM_NEWLINK event before processing notification from kernel to avoid infinite loop;
        // the event only comes once the netlink socket is open (a persistent interface is set down before)
        if (sNetlinkFd >= 0)
        {
            sIsSyncingState = true;
        }
#endif
    }

#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
    // The host's link state is what was just set (see `sIsHostNetifUp`).
    sIsHostNetifUp = aState;
#endif

exit:
    if (error != OT_ERROR_NONE)
    {
        LogWarn("Failed to update state %s", otThreadErrorToString(error));
    }
}

static void UpdateLink(otInstance *aInstance)
{
    assert(gInstance == aInstance);
    SetLinkState(aInstance, otIp6IsEnabled(aInstance));
}

#ifdef __linux__
template <size_t N> otError AddRoute(const uint8_t (&aAddress)[N], uint8_t aPrefixLen, uint32_t aPriority)
{
    constexpr unsigned int kBufSize = 128;
    struct
    {
        struct nlmsghdr header;
        struct rtmsg    msg;
        char            buf[kBufSize];
    } req{};
    unsigned int netifIdx = otSysGetThreadNetifIndex();
    char         addrStrBuf[INET6_ADDRSTRLEN];
    otError      error = OT_ERROR_NONE;

    static_assert(N == sizeof(in6_addr) || N == sizeof(in_addr), "aAddress should be 4 octets or 16 octets");

    VerifyOrExit(netifIdx > 0, error = OT_ERROR_INVALID_STATE);
    VerifyOrExit(sNetlinkFd >= 0, error = OT_ERROR_INVALID_STATE);

    req.header.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_EXCL;

    req.header.nlmsg_len  = NLMSG_LENGTH(sizeof(rtmsg));
    req.header.nlmsg_type = RTM_NEWROUTE;
    req.header.nlmsg_pid  = 0;
    req.header.nlmsg_seq  = ++sNetlinkSequence;

    req.msg.rtm_family   = (N == sizeof(in6_addr) ? AF_INET6 : AF_INET);
    req.msg.rtm_src_len  = 0;
    req.msg.rtm_dst_len  = aPrefixLen;
    req.msg.rtm_tos      = 0;
    req.msg.rtm_scope    = RT_SCOPE_UNIVERSE;
    req.msg.rtm_type     = RTN_UNICAST;
    req.msg.rtm_table    = RT_TABLE_MAIN;
    req.msg.rtm_protocol = RTPROT_BOOT;
    req.msg.rtm_flags    = 0;

    AddRtAttr(reinterpret_cast<nlmsghdr *>(&req), sizeof(req), RTA_DST, aAddress, sizeof(aAddress));
    AddRtAttrUint32(&req.header, sizeof(req), RTA_PRIORITY, aPriority);
    AddRtAttrUint32(&req.header, sizeof(req), RTA_OIF, netifIdx);

    inet_ntop(req.msg.rtm_family, aAddress, addrStrBuf, sizeof(addrStrBuf));

    error = SendNetlinkMessage(&req, req.header.nlmsg_len);
    if (error != OT_ERROR_NONE)
    {
        LogInfo("Failed to send request#%u to add route %s/%u: %s", sNetlinkSequence, addrStrBuf, aPrefixLen,
                otThreadErrorToString(error));
        ExitNow();
    }
    else
    {
        LogInfo("Sent request#%u to add route %s/%u", sNetlinkSequence, addrStrBuf, aPrefixLen);
        RecordPendingNetlinkRequest(sNetlinkSequence, req.header.nlmsg_type, &req, req.header.nlmsg_len);
    }
exit:
    return error;
}

template <size_t N> otError DeleteRoute(const uint8_t (&aAddress)[N], uint8_t aPrefixLen)
{
    constexpr unsigned int kBufSize = 512;
    struct
    {
        struct nlmsghdr header;
        struct rtmsg    msg;
        char            buf[kBufSize];
    } req{};
    unsigned int netifIdx = otSysGetThreadNetifIndex();
    char         addrStrBuf[INET6_ADDRSTRLEN];
    otError      error = OT_ERROR_NONE;

    static_assert(N == sizeof(in6_addr) || N == sizeof(in_addr), "aAddress should be 4 octets or 16 octets");

    VerifyOrExit(netifIdx > 0, error = OT_ERROR_INVALID_STATE);
    VerifyOrExit(sNetlinkFd >= 0, error = OT_ERROR_INVALID_STATE);

    req.header.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_NONREC;

    req.header.nlmsg_len  = NLMSG_LENGTH(sizeof(rtmsg));
    req.header.nlmsg_type = RTM_DELROUTE;
    req.header.nlmsg_pid  = 0;
    req.header.nlmsg_seq  = ++sNetlinkSequence;

    req.msg.rtm_family   = (N == sizeof(in6_addr) ? AF_INET6 : AF_INET);
    req.msg.rtm_src_len  = 0;
    req.msg.rtm_dst_len  = aPrefixLen;
    req.msg.rtm_tos      = 0;
    req.msg.rtm_scope    = RT_SCOPE_UNIVERSE;
    req.msg.rtm_type     = RTN_UNICAST;
    req.msg.rtm_table    = RT_TABLE_MAIN;
    req.msg.rtm_protocol = RTPROT_BOOT;
    req.msg.rtm_flags    = 0;

    AddRtAttr(reinterpret_cast<nlmsghdr *>(&req), sizeof(req), RTA_DST, &aAddress, sizeof(aAddress));
    AddRtAttrUint32(&req.header, sizeof(req), RTA_OIF, netifIdx);

    inet_ntop(req.msg.rtm_family, aAddress, addrStrBuf, sizeof(addrStrBuf));

    error = SendNetlinkMessage(&req, req.header.nlmsg_len);
    if (error != OT_ERROR_NONE)
    {
        LogInfo("Failed to send request#%u to delete route %s/%u: %s", sNetlinkSequence, addrStrBuf, aPrefixLen,
                otThreadErrorToString(error));
        ExitNow();
    }
    else
    {
        LogInfo("Sent request#%u to delete route %s/%u", sNetlinkSequence, addrStrBuf, aPrefixLen);
        RecordPendingNetlinkRequest(sNetlinkSequence, req.header.nlmsg_type, &req, req.header.nlmsg_len);
    }

exit:
    return error;
}

static otError SendAddressLabelRequest(const otIp6Address &aAddress, uint8_t aPrefixLen, uint32_t aLabel, bool aIsAdded)
{
    constexpr unsigned int kBufSize = 128;
    struct
    {
        struct nlmsghdr     header;
        struct ifaddrlblmsg msg;
        char                buf[kBufSize];
    } req{};
    unsigned int netifIdx = otSysGetThreadNetifIndex();
    otError      error    = OT_ERROR_NONE;

    VerifyOrExit(netifIdx > 0, error = OT_ERROR_INVALID_STATE);
    VerifyOrExit(sNetlinkFd >= 0, error = OT_ERROR_INVALID_STATE);

    req.header.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | (aIsAdded ? (NLM_F_CREATE | NLM_F_REPLACE) : 0);
    req.header.nlmsg_len   = NLMSG_LENGTH(sizeof(ifaddrlblmsg));
    req.header.nlmsg_type  = aIsAdded ? RTM_NEWADDRLABEL : RTM_DELADDRLABEL;
    req.header.nlmsg_pid   = 0;
    req.header.nlmsg_seq   = ++sNetlinkSequence;

    req.msg.ifal_family    = AF_INET6;
    req.msg.ifal_prefixlen = aPrefixLen;
    req.msg.ifal_flags     = 0;
    req.msg.ifal_index     = netifIdx;
    req.msg.ifal_seq       = 0;

    AddRtAttr(&req.header, sizeof(req), IFAL_ADDRESS, &aAddress, sizeof(aAddress));
    // Linux `ip6addrlbl_newdel()` validates `IFAL_LABEL` before dispatching `RTM_DELADDRLABEL`.
    AddRtAttrUint32(&req.header, sizeof(req), IFAL_LABEL, aLabel);

    error = SendNetlinkMessage(&req, req.header.nlmsg_len);

    if (error != OT_ERROR_NONE)
    {
        LogWarn("Failed to send request#%u to %s address label %s/%u: %s", sNetlinkSequence,
                aIsAdded ? "add" : "delete", Ip6AddressString(&aAddress).AsCString(), aPrefixLen,
                otThreadErrorToString(error));
    }
    else
    {
        LogInfo("Sent request#%u to %s address label %s/%u with label %u", sNetlinkSequence,
                aIsAdded ? "add" : "delete", Ip6AddressString(&aAddress).AsCString(), aPrefixLen, aLabel);
        RecordPendingNetlinkRequest(sNetlinkSequence, req.header.nlmsg_type, &req, req.header.nlmsg_len);
    }

exit:
    return error;
}

static otError AddAddressLabel(const otIp6Address &aAddress, uint8_t aPrefixLen, uint32_t aLabel)
{
    return SendAddressLabelRequest(aAddress, aPrefixLen, aLabel, /* aIsAdded */ true);
}

static otError DeleteAddressLabel(const otIp6Address &aAddress, uint8_t aPrefixLen, uint32_t aLabel)
{
    return SendAddressLabelRequest(aAddress, aPrefixLen, aLabel, /* aIsAdded */ false);
}

static void DeleteAddressLabels(void)
{
    if (sIsUlaPrefixLabeled)
    {
        IgnoreError(DeleteAddressLabel(kUlaPrefix, kUlaPrefixLength, kDefaultAddrLabel));
        sIsUlaPrefixLabeled = false;
    }

    if (sIsMeshLocalPrefixLabeled)
    {
        otIp6Address address{};

        memcpy(address.mFields.m8, sLabeledMeshLocalPrefix.m8, sizeof(sLabeledMeshLocalPrefix));
        IgnoreError(DeleteAddressLabel(address, OT_IP6_PREFIX_BITSIZE, kMeshLocalAddrLabel));
        sIsMeshLocalPrefixLabeled = false;
    }

    memset(&sLabeledMeshLocalPrefix, 0, sizeof(sLabeledMeshLocalPrefix));
}

static void UpdateAddressLabels(otInstance *aInstance)
{
    const otMeshLocalPrefix *prefix = otIp6IsEnabled(aInstance) ? otThreadGetMeshLocalPrefix(aInstance) : nullptr;

    if (prefix == nullptr)
    {
        DeleteAddressLabels();
        ExitNow();
    }

    if (!sIsMeshLocalPrefixLabeled || (memcmp(&sLabeledMeshLocalPrefix, prefix, sizeof(otMeshLocalPrefix)) != 0))
    {
        otIp6Address address{};

        memcpy(address.mFields.m8, prefix->m8, sizeof(*prefix));
        SuccessOrExit(AddAddressLabel(address, OT_IP6_PREFIX_BITSIZE, kMeshLocalAddrLabel));

        if (sIsMeshLocalPrefixLabeled)
        {
            memcpy(address.mFields.m8, sLabeledMeshLocalPrefix.m8, sizeof(sLabeledMeshLocalPrefix));
            IgnoreError(DeleteAddressLabel(address, OT_IP6_PREFIX_BITSIZE, kMeshLocalAddrLabel));
        }

        sLabeledMeshLocalPrefix   = *prefix;
        sIsMeshLocalPrefixLabeled = true;
    }

    // Override Linux's global `fc00::/7` label (5) on the Thread netif so non-mesh-local ULAs
    // (ULA OMR, ULA NAT64 prefix, ULA external routes) share the default label (1) with GUAs.
    if (!sIsUlaPrefixLabeled)
    {
        if (AddAddressLabel(kUlaPrefix, kUlaPrefixLength, kDefaultAddrLabel) == OT_ERROR_NONE)
        {
            sIsUlaPrefixLabeled = true;
        }
    }

exit:
    return;
}
#endif // __linux__

#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
#if OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE || OPENTHREAD_POSIX_CONFIG_INSTALL_EXTERNAL_ROUTES_ENABLE || \
    OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
static uint32_t sRouteMessageSequence = 0;

// The addresses of a routing socket message are stored rounded up: to 4 bytes on Apple, to `sizeof(long)` on
// FreeBSD (`SA_SIZE`), to 8 bytes on NetBSD (`RT_ROUNDUP`, which <net/route.h> exposes under _NETBSD_SOURCE only);
// an empty address (the default route's netmask) takes one unit.
static size_t RouteSockaddrSize(size_t aLength)
{
#if defined(__FreeBSD__)
    constexpr size_t kAlign = sizeof(long);
#elif defined(__NetBSD__)
    constexpr size_t kAlign = sizeof(uint64_t);
#else
    constexpr size_t kAlign = sizeof(uint32_t);
#endif

    return (aLength == 0) ? kAlign : ((aLength + kAlign - 1) & ~(kAlign - 1));
}

struct RouteMessage
{
    struct rt_msghdr mHeader;
    uint8_t          mAddresses[2 * sizeof(struct sockaddr_in6) + 2 * sizeof(struct sockaddr_dl) + 4 * sizeof(long)];
};

// The destination of a kernel route: an IPv6 prefix, or an IPv4 CIDR for the traffic of the NAT64 translator.
struct RoutePrefix
{
    sa_family_t mFamily;                       ///< AF_INET6 or AF_INET.
    uint8_t     mLength;                       ///< The prefix length in bits.
    uint8_t     mAddress[OT_IP6_ADDRESS_SIZE]; ///< The address; its first OT_IP4_ADDRESS_SIZE bytes for AF_INET.

    uint8_t AddressSize(void) const { return (mFamily == AF_INET) ? OT_IP4_ADDRESS_SIZE : OT_IP6_ADDRESS_SIZE; }
    uint8_t AddressBits(void) const { return static_cast<uint8_t>(AddressSize() * 8); }
};

// The destination with its host bits cleared and its length clamped to the address size. The kernel keys a route by
// its masked destination, but RTM_GET looks the address up as given and lands on the most specific entry covering
// it, so with a host route to one of the prefix's addresses present (cloned from the interface route, say) the
// route asked for would go unreported.
static RoutePrefix MakeRoutePrefix(sa_family_t aFamily, const uint8_t *aAddress, uint8_t aLength)
{
    RoutePrefix prefix = {};
    uint8_t     bytes;
    uint8_t     bits;

    prefix.mFamily = aFamily;
    prefix.mLength = OT_MIN(aLength, prefix.AddressBits());

    bytes = prefix.mLength / 8;
    bits  = prefix.mLength % 8;

    memcpy(prefix.mAddress, aAddress, bytes);

    if (bits != 0)
    {
        prefix.mAddress[bytes] = static_cast<uint8_t>(aAddress[bytes] & (0xff << (8 - bits)));
    }

    return prefix;
}

static RoutePrefix ToRoutePrefix(const otIp6Prefix &aPrefix)
{
    return MakeRoutePrefix(AF_INET6, aPrefix.mPrefix.mFields.m8, aPrefix.mLength);
}

#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
static RoutePrefix ToRoutePrefix(const otIp4Cidr &aCidr)
{
    return MakeRoutePrefix(AF_INET, aCidr.mAddress.mFields.m8, aCidr.mLength);
}
#endif

static void RoutePrefixToString(const RoutePrefix &aPrefix, char *aBuffer, uint16_t aSize)
{
    if (aPrefix.mFamily == AF_INET)
    {
        otIp4Cidr cidr;

        memcpy(cidr.mAddress.mFields.m8, aPrefix.mAddress, OT_IP4_ADDRESS_SIZE);
        cidr.mLength = aPrefix.mLength;
        otIp4CidrToString(&cidr, aBuffer, aSize);
    }
    else
    {
        otIp6Prefix prefix;

        memcpy(prefix.mPrefix.mFields.m8, aPrefix.mAddress, OT_IP6_ADDRESS_SIZE);
        prefix.mLength = aPrefix.mLength;
        otIp6PrefixToString(&prefix, aBuffer, aSize);
    }
}

// Whether `aAddress` lies within `aPrefix`.
static bool IsInPrefix(const uint8_t *aAddress, const RoutePrefix &aPrefix)
{
    uint8_t bytes = aPrefix.mLength / 8;
    uint8_t bits  = aPrefix.mLength % 8;
    bool    match = (memcmp(aAddress, aPrefix.mAddress, bytes) == 0);

    if (match && (bits != 0))
    {
        uint8_t mask = static_cast<uint8_t>(0xff << (8 - bits));

        match = (((aAddress[bytes] ^ aPrefix.mAddress[bytes]) & mask) == 0);
    }

    return match;
}

// Fills `aMask` with `aLength` leading one bits.
static void FillNetmask(uint8_t *aMask, uint8_t aSize, uint8_t aLength)
{
    memset(aMask, 0, aSize);

    for (uint8_t i = 0; (i < aSize) && (aLength > 0); i++)
    {
        uint8_t bits = (aLength >= 8) ? 8 : aLength;

        aMask[i] = static_cast<uint8_t>(0xff << (8 - bits));
        aLength  = static_cast<uint8_t>(aLength - bits);
    }
}

// Where the address bytes of a socket address of `aFamily` start. The kernel trims the socket addresses it reports
// to their last significant byte, so a `struct sockaddr_in` or `sockaddr_in6` need not fit in one, and `struct
// sockaddr` is byte-aligned; the bytes are reached by their offset rather than through a cast.
static size_t SockaddrAddressOffset(sa_family_t aFamily)
{
    return (aFamily == AF_INET) ? offsetof(struct sockaddr_in, sin_addr) : offsetof(struct sockaddr_in6, sin6_addr);
}

// Writes a socket address of `aPrefix`'s family holding `aAddress` at `aCursor`; returns the rounded size it takes.
static size_t AppendRouteSockaddr(uint8_t *aCursor, const RoutePrefix &aPrefix, const uint8_t *aAddress)
{
    size_t length;

    if (aPrefix.mFamily == AF_INET)
    {
        struct sockaddr_in sin = {};

        sin.sin_len    = sizeof(sin);
        sin.sin_family = AF_INET;
        memcpy(&sin.sin_addr, aAddress, sizeof(sin.sin_addr));
        memcpy(aCursor, &sin, sizeof(sin));
        length = sizeof(sin);
    }
    else
    {
        struct sockaddr_in6 sin6 = {};

        sin6.sin6_len    = sizeof(sin6);
        sin6.sin6_family = AF_INET6;
        memcpy(&sin6.sin6_addr, aAddress, sizeof(sin6.sin6_addr));
        memcpy(aCursor, &sin6, sizeof(sin6));
        length = sizeof(sin6);
    }

    return RouteSockaddrSize(length);
}

// Builds an RTM_ADD, RTM_DELETE or RTM_GET for the route to `aPrefix` through the Thread interface, as
// `route add -net ... -interface` does: the destination, the interface by index as a link-level gateway (RTM_ADD
// and RTM_DELETE) or an empty link-level address for the kernel to name the interface in (RTM_GET, which NetBSD
// answers with the index only when asked), and the netmask unless the prefix is a full address.
static void BuildRouteMessage(RouteMessage &aMessage, uint8_t aType, const RoutePrefix &aPrefix)
{
    struct sockaddr_dl link = {};
    uint8_t           *cursor;

    aMessage = {};
    cursor   = aMessage.mAddresses;

    link.sdl_len    = sizeof(link);
    link.sdl_family = AF_LINK;

    aMessage.mHeader.rtm_version = RTM_VERSION;
    aMessage.mHeader.rtm_type    = aType;
    aMessage.mHeader.rtm_flags   = RTF_UP | RTF_STATIC;
    aMessage.mHeader.rtm_addrs   = RTA_DST;
    aMessage.mHeader.rtm_pid     = getpid();
    aMessage.mHeader.rtm_seq     = static_cast<int>(++sRouteMessageSequence);

    cursor += AppendRouteSockaddr(cursor, aPrefix, aPrefix.mAddress);

    if (aType != RTM_GET)
    {
        link.sdl_index = static_cast<unsigned short>(otSysGetThreadNetifIndex());

        aMessage.mHeader.rtm_addrs |= RTA_GATEWAY;
        memcpy(cursor, &link, sizeof(link));
        cursor += RouteSockaddrSize(sizeof(link));
    }

    if (aPrefix.mLength >= aPrefix.AddressBits())
    {
        aMessage.mHeader.rtm_flags |= RTF_HOST;
    }
    else
    {
        uint8_t netmask[OT_IP6_ADDRESS_SIZE];

        FillNetmask(netmask, aPrefix.AddressSize(), aPrefix.mLength);

        aMessage.mHeader.rtm_addrs |= RTA_NETMASK;
        cursor += AppendRouteSockaddr(cursor, aPrefix, netmask);
    }

    if (aType == RTM_GET)
    {
        aMessage.mHeader.rtm_addrs |= RTA_IFP;
        memcpy(cursor, &link, sizeof(link));
        cursor += RouteSockaddrSize(sizeof(link));
    }

    aMessage.mHeader.rtm_msglen =
        static_cast<unsigned short>(sizeof(aMessage.mHeader) + static_cast<size_t>(cursor - aMessage.mAddresses));
}

// The prefix length of a netmask as the kernel reports it: trimmed to its last non-zero byte, its family often
// left unset, so the destination's family says where its address bytes start.
static uint8_t RouteNetmaskLength(const struct sockaddr *aNetmask, const RoutePrefix &aPrefix)
{
    const uint8_t *bytes  = reinterpret_cast<const uint8_t *>(aNetmask);
    size_t         offset = SockaddrAddressOffset(aPrefix.mFamily);
    size_t         count  = 0;
    uint8_t        length = 0;

    if (aNetmask->sa_len > offset)
    {
        count = OT_MIN(static_cast<size_t>(aNetmask->sa_len) - offset, static_cast<size_t>(aPrefix.AddressSize()));
    }

    // Leading ones up to the first zero bit; a mask with holes counts as the prefix before the first one.
    for (size_t i = 0; i < count; i++)
    {
        uint8_t bit;

        for (bit = 0x80; (bit != 0) && (bytes[offset + i] & bit); bit >>= 1)
        {
            length++;
        }

        if (bit != 0)
        {
            break;
        }
    }

    return length;
}

enum RouteLookupResult : uint8_t
{
    kRouteAbsent,        ///< No route to exactly the prefix.
    kRouteOnThreadNetif, ///< The route to the prefix goes through the Thread interface.
    kRouteElsewhere,     ///< The route to the prefix goes through another interface.
    kRouteUnknown,       ///< The lookup failed.
};

// Looks the kernel's route to exactly `aPrefix` up. The BSDs keep one route per destination and netmask, whoever
// added it, and XNU and NetBSD delete by destination and netmask alone, so a route the host or another process owns
// must be left alone. Asked with RTM_GET on a socket of its own, since the shared one is read by the mainloop; the
// kernel may answer with a covering route (the default route, a shorter prefix), which is not the one asked for.
static RouteLookupResult LookUpRoute(const RoutePrefix &aPrefix)
{
    static constexpr size_t kReplySize = 1024;

    RouteLookupResult result = kRouteUnknown;
    int               fd     = -1;
    struct timeval    timeout;
    RouteMessage      request;
    union
    {
        struct rt_msghdr mHeader;
        uint8_t          mBytes[kReplySize];
    } reply;
    ssize_t                len;
    const uint8_t         *cursor;
    const struct sockaddr *dst     = nullptr;
    const struct sockaddr *netmask = nullptr;

    fd = ot::Posix::SocketWithCloseExec(PF_ROUTE, SOCK_RAW, aPrefix.mFamily, ot::Posix::kSocketBlock);
    VerifyOrExit(fd >= 0, LogWarn("Failed to open a routing socket: %s", strerror(errno)));

    // The answer comes with the write or right after it; a bounded wait keeps a lost one from stalling the daemon.
    timeout.tv_sec  = 1;
    timeout.tv_usec = 0;
    VerifyOrExit(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0,
                 LogWarn("Failed to set the routing socket's timeout: %s", strerror(errno)));

    BuildRouteMessage(request, RTM_GET, aPrefix);

    if (write(fd, &request, request.mHeader.rtm_msglen) < 0)
    {
        if (errno == ESRCH)
        {
            result = kRouteAbsent;
        }
        else
        {
            LogWarn("Failed to look up a route: %s", strerror(errno));
        }

        ExitNow();
    }

    // The answer carries our pid and sequence number; anything else is an unrelated message.
    do
    {
        do
        {
            len = read(fd, reply.mBytes, sizeof(reply.mBytes));
        } while ((len < 0) && (errno == EINTR));

        if (len < static_cast<ssize_t>(sizeof(reply.mHeader)))
        {
            LogWarn("Failed to read the route lookup: %s", (len < 0) ? strerror(errno) : "short message");
            ExitNow();
        }
    } while ((reply.mHeader.rtm_pid != request.mHeader.rtm_pid) || (reply.mHeader.rtm_seq != request.mHeader.rtm_seq) ||
             (reply.mHeader.rtm_type != RTM_GET));

    // The destination and the netmask of the route found.
    cursor = reply.mBytes + sizeof(reply.mHeader);

    for (unsigned int index = 0; index < RTAX_MAX; index++)
    {
        const struct sockaddr *sa;

        if ((reply.mHeader.rtm_addrs & (1 << index)) == 0)
        {
            continue;
        }

        VerifyOrExit(cursor + sizeof(sa->sa_len) <= reply.mBytes + len);
        sa = reinterpret_cast<const struct sockaddr *>(cursor);
        VerifyOrExit(cursor + RouteSockaddrSize(sa->sa_len) <= reply.mBytes + len);

        if (index == RTAX_DST)
        {
            dst = sa;
        }
        else if (index == RTAX_NETMASK)
        {
            netmask = sa;
        }

        cursor += RouteSockaddrSize(sa->sa_len);
    }

    result = kRouteAbsent;

    // The kernel keys a route by its masked destination, so the request's host bits do not count.
    VerifyOrExit(dst != nullptr && dst->sa_family == aPrefix.mFamily &&
                 dst->sa_len >=
                     ((aPrefix.mFamily == AF_INET) ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6)));
    VerifyOrExit(IsInPrefix(reinterpret_cast<const uint8_t *>(dst) + SockaddrAddressOffset(aPrefix.mFamily), aPrefix));

    if (aPrefix.mLength >= aPrefix.AddressBits())
    {
        VerifyOrExit(reply.mHeader.rtm_flags & RTF_HOST);
    }
    else
    {
        VerifyOrExit(((reply.mHeader.rtm_flags & RTF_HOST) == 0) && (netmask != nullptr) &&
                     (RouteNetmaskLength(netmask, aPrefix) == aPrefix.mLength));
    }

    result = (reply.mHeader.rtm_index == otSysGetThreadNetifIndex()) ? kRouteOnThreadNetif : kRouteElsewhere;

exit:
    if (fd >= 0)
    {
        close(fd);
    }

    return result;
}

static otError AddRoute(const RoutePrefix &aPrefix, uint32_t aPriority)
{
    otError      error = OT_ERROR_NONE;
    RouteMessage request;
    char         prefixString[OT_IP6_PREFIX_STRING_SIZE];

    // Routes have no priority on the BSDs: one route per destination, whoever added it. A default route through
    // the Thread interface would collide with the host's (EEXIST) or become it, where Linux keeps it behind the
    // host's by its metric; the prefix is tracked without a kernel route.
    OT_UNUSED_VARIABLE(aPriority);

    RoutePrefixToString(aPrefix, prefixString, sizeof(prefixString));

    VerifyOrExit(otSysGetThreadNetifIndex() > 0 && sNetlinkFd >= 0, error = OT_ERROR_INVALID_STATE);
    VerifyOrExit(aPrefix.mLength > 0,
                 LogInfo("Tracking %s without a kernel route: no default route through %s", prefixString, gNetifName));

    BuildRouteMessage(request, RTM_ADD, aPrefix);

    if (write(sNetlinkFd, &request, request.mHeader.rtm_msglen) < 0)
    {
        // EEXIST: a route to the prefix is there already, ours or somebody else's.
        if (errno != EEXIST)
        {
            LogWarn("Failed to add route %s: %s", prefixString, strerror(errno));
            ExitNow(error = OT_ERROR_FAILED);
        }

        if (LookUpRoute(aPrefix) == kRouteOnThreadNetif)
        {
            LogInfo("Route %s exists already through %s", prefixString, gNetifName);
        }
        else
        {
            LogWarn("Not installing route %s: another route to it exists", prefixString);
            error = OT_ERROR_FAILED;
        }

        ExitNow();
    }

    LogInfo("Added route %s through %s", prefixString, gNetifName);

exit:
    return error;
}

static otError DeleteRoute(const RoutePrefix &aPrefix)
{
    otError      error = OT_ERROR_NONE;
    RouteMessage request;
    char         prefixString[OT_IP6_PREFIX_STRING_SIZE];

    RoutePrefixToString(aPrefix, prefixString, sizeof(prefixString));

    VerifyOrExit(otSysGetThreadNetifIndex() > 0 && sNetlinkFd >= 0, error = OT_ERROR_INVALID_STATE);
    VerifyOrExit(aPrefix.mLength > 0, LogInfo("No kernel route was installed for %s", prefixString));

    // Deleting by destination and netmask would remove whatever route is there now.
    switch (LookUpRoute(aPrefix))
    {
    case kRouteOnThreadNetif:
        break;
    case kRouteAbsent:
        LogInfo("Route %s is gone already", prefixString);
        ExitNow();
    case kRouteElsewhere:
        LogWarn("Not deleting route %s: it is not through %s any more", prefixString, gNetifName);
        ExitNow();
    case kRouteUnknown:
        ExitNow(error = OT_ERROR_FAILED);
    }

    BuildRouteMessage(request, RTM_DELETE, aPrefix);

    if (write(sNetlinkFd, &request, request.mHeader.rtm_msglen) < 0)
    {
        if (errno != ESRCH)
        {
            LogWarn("Failed to delete route %s: %s", prefixString, strerror(errno));
            ExitNow(error = OT_ERROR_FAILED);
        }

        LogInfo("Route %s is gone already", prefixString);
        ExitNow();
    }

    LogInfo("Deleted route %s through %s", prefixString, gNetifName);

exit:
    return error;
}

static otError AddRoute(const otIp6Prefix &aPrefix, uint32_t aPriority)
{
    return AddRoute(ToRoutePrefix(aPrefix), aPriority);
}

static otError DeleteRoute(const otIp6Prefix &aPrefix) { return DeleteRoute(ToRoutePrefix(aPrefix)); }

#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
// The BSDs install a route through an interface only when the interface has an address of the route's family (XNU's
// ifa_ifwithroute answers ENETUNREACH otherwise), and the Thread interface has no IPv4 address of its own. For as long
// as the CIDR route is installed it carries the CIDR's network address: on a point-to-point interface (utun) with
// itself as the peer, the way VPN tunnels configure a utun; on a tun in broadcast mode (FreeBSD, NetBSD) without a
// peer, since the same field names the broadcast address there. The translator never hands that address out: for
// prefixes up to /30 it uses the host ids between the network and the broadcast address. A /31 or /32 leaves no
// address to spare.
static otError SetIp4Address(const otIp4Cidr &aIp4Cidr, bool aIsAdded)
{
    otError            error = OT_ERROR_NONE;
    int                fd    = -1;
    struct sockaddr_in address;
    struct sockaddr_in netmask;
    char               addressString[OT_IP4_ADDRESS_STRING_SIZE];
    otIp4Address       networkAddress;

    VerifyOrExit((aIp4Cidr.mLength > 0) && (aIp4Cidr.mLength <= 30), error = OT_ERROR_INVALID_ARGS;
                 LogWarn("No address to spare for %s on a /%u NAT64 CIDR", gNetifName, aIp4Cidr.mLength));

    networkAddress.mFields.m32 = aIp4Cidr.mAddress.mFields.m32 & htonl(~0u << (32 - aIp4Cidr.mLength));

    otIp4AddressToString(&networkAddress, addressString, sizeof(addressString));

    memset(&address, 0, sizeof(address));
    address.sin_len    = sizeof(address);
    address.sin_family = AF_INET;
    memcpy(&address.sin_addr, networkAddress.mFields.m8, sizeof(address.sin_addr));

    memset(&netmask, 0, sizeof(netmask));
    netmask.sin_len         = sizeof(netmask);
    netmask.sin_family      = AF_INET;
    netmask.sin_addr.s_addr = htonl(0xffffffff);

    fd = ot::Posix::SocketWithCloseExec(AF_INET, SOCK_DGRAM, IPPROTO_IP, ot::Posix::kSocketBlock);
    VerifyOrExit(fd >= 0, error = OT_ERROR_FAILED; LogWarn("Failed to open an IPv4 socket: %s", strerror(errno)));

    if (aIsAdded)
    {
        struct ifaliasreq request;
        struct ifreq      flagsRequest;

        memset(&flagsRequest, 0, sizeof(flagsRequest));
        strlcpy(flagsRequest.ifr_name, gNetifName, sizeof(flagsRequest.ifr_name));
        VerifyOrExit(ioctl(fd, SIOCGIFFLAGS, &flagsRequest) == 0, error = OT_ERROR_FAILED;
                     LogWarn("Failed to query the flags of %s: %s", gNetifName, strerror(errno)));

        memset(&request, 0, sizeof(request));
        strlcpy(request.ifra_name, gNetifName, sizeof(request.ifra_name));
        memcpy(&request.ifra_addr, &address, sizeof(address));

        if ((flagsRequest.ifr_flags & IFF_POINTOPOINT) != 0)
        {
            memcpy(&request.ifra_broadaddr, &address, sizeof(address));
        }

        memcpy(&request.ifra_mask, &netmask, sizeof(netmask));

        VerifyOrExit(ioctl(fd, SIOCAIFADDR, &request) == 0, error = OT_ERROR_FAILED;
                     LogWarn("Failed to add %s to %s: %s", addressString, gNetifName, strerror(errno)));
    }
    else
    {
        struct ifreq request;

        memset(&request, 0, sizeof(request));
        strlcpy(request.ifr_name, gNetifName, sizeof(request.ifr_name));
        memcpy(&request.ifr_addr, &address, sizeof(address));

        VerifyOrExit((ioctl(fd, SIOCDIFADDR, &request) == 0) || (errno == EADDRNOTAVAIL), error = OT_ERROR_FAILED;
                     LogWarn("Failed to remove %s from %s: %s", addressString, gNetifName, strerror(errno)));
    }

    LogInfo("%s %s %s %s for the NAT64 CIDR route", aIsAdded ? "Added" : "Removed", addressString,
            aIsAdded ? "to" : "from", gNetifName);

exit:
    if (fd >= 0)
    {
        close(fd);
    }

    return error;
}

static otError AddIp4Route(const otIp4Cidr &aIp4Cidr, uint32_t aPriority)
{
    otError error;

    SuccessOrExit(error = SetIp4Address(aIp4Cidr, /* aIsAdded */ true));

    error = AddRoute(ToRoutePrefix(aIp4Cidr), aPriority);

    if (error != OT_ERROR_NONE)
    {
        IgnoreError(SetIp4Address(aIp4Cidr, /* aIsAdded */ false));
    }

exit:
    return error;
}

static otError DeleteIp4Route(const otIp4Cidr &aIp4Cidr)
{
    otError error = DeleteRoute(ToRoutePrefix(aIp4Cidr));

    IgnoreError(SetIp4Address(aIp4Cidr, /* aIsAdded */ false));

    return error;
}
#endif // OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
#endif // OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE || ... || OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
#endif // defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)

#if defined(__linux__) &&                                                                                           \
    (OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE || OPENTHREAD_POSIX_CONFIG_INSTALL_EXTERNAL_ROUTES_ENABLE || \
     OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE)
static otError AddRoute(const otIp6Prefix &aPrefix, uint32_t aPriority)
{
    return AddRoute(aPrefix.mPrefix.mFields.m8, aPrefix.mLength, aPriority);
}

static otError DeleteRoute(const otIp6Prefix &aPrefix)
{
    return DeleteRoute(aPrefix.mPrefix.mFields.m8, aPrefix.mLength);
}
#endif

#if OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE || OPENTHREAD_POSIX_CONFIG_INSTALL_EXTERNAL_ROUTES_ENABLE
static bool IsCoveredByMeshLocalPrefix(otInstance *aInstance, const otIp6Prefix &aPrefix)
{
    bool                     isCovered = false;
    const otMeshLocalPrefix *mlPrefix  = otThreadGetMeshLocalPrefix(aInstance);
    otIp6Prefix              meshLocalPrefix{};

    VerifyOrExit(mlPrefix != nullptr);
    memcpy(meshLocalPrefix.mPrefix.mFields.m8, mlPrefix->m8, sizeof(mlPrefix->m8));
    meshLocalPrefix.mLength = OT_IP6_PREFIX_BITSIZE;
    isCovered               = IsIp6PrefixCoveredBy(aPrefix, meshLocalPrefix);

exit:
    return isCovered;
}
#endif

#if OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE
static bool OverlapsInfraOnLinkPrefix(otInstance *aInstance, const otIp6Prefix &aPrefix)
{
    bool overlaps = false;

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
    otIp6Prefix                        onLinkPrefix;
    otBorderRoutingPrefixTableIterator iterator;
    otBorderRoutingPrefixTableEntry    entry;

    if ((otBorderRoutingGetOnLinkPrefix(aInstance, &onLinkPrefix) == OT_ERROR_NONE) && (onLinkPrefix.mLength > 0) &&
        DoIp6PrefixesOverlap(aPrefix, onLinkPrefix))
    {
        ExitNow(overlaps = true);
    }

    otBorderRoutingPrefixTableInitIterator(aInstance, &iterator);
    while (otBorderRoutingGetNextPrefixTableEntry(aInstance, &iterator, &entry) == OT_ERROR_NONE)
    {
        if (entry.mIsOnLink && (entry.mPrefix.mLength > 0) && DoIp6PrefixesOverlap(aPrefix, entry.mPrefix))
        {
            ExitNow(overlaps = true);
        }
    }

exit:
#else
    OT_UNUSED_VARIABLE(aInstance);
    OT_UNUSED_VARIABLE(aPrefix);
#endif

    return overlaps;
}

static bool ShouldInstallOmrRoute(otInstance *aInstance, const otIp6Prefix &aPrefix)
{
    return otNetDataContainsOmrPrefix(aInstance, &aPrefix) && !IsCoveredByMeshLocalPrefix(aInstance, aPrefix) &&
           !OverlapsInfraOnLinkPrefix(aInstance, aPrefix);
}

static bool HasAddedOmrRoute(const otIp6Prefix &aOmrPrefix)
{
    bool found = false;

    for (uint8_t i = 0; i < sAddedOmrRoutesNum; ++i)
    {
        if (otIp6ArePrefixesEqual(&sAddedOmrRoutes[i], &aOmrPrefix))
        {
            found = true;
            break;
        }
    }

    return found;
}

static otError AddOmrRoute(const otIp6Prefix &aPrefix)
{
    otError error;

    VerifyOrExit(sAddedOmrRoutesNum < kMaxOmrRoutesNum, error = OT_ERROR_NO_BUFS);

    error = AddRoute(aPrefix, kOmrRoutesPriority);
exit:
    return error;
}

static void UpdateOmrRoutes(otInstance *aInstance)
{
    otError               error;
    otNetworkDataIterator iterator = OT_NETWORK_DATA_ITERATOR_INIT;
    otBorderRouterConfig  config;
    char                  prefixString[OT_IP6_PREFIX_STRING_SIZE];

    // Remove kernel routes if the OMR prefix is removed or no longer eligible
    for (int i = 0; i < static_cast<int>(sAddedOmrRoutesNum); ++i)
    {
        if (ShouldInstallOmrRoute(aInstance, sAddedOmrRoutes[i]))
        {
            continue;
        }

        otIp6PrefixToString(&sAddedOmrRoutes[i], prefixString, sizeof(prefixString));
        if ((error = DeleteRoute(sAddedOmrRoutes[i])) != OT_ERROR_NONE)
        {
            LogWarn("Failed to delete an OMR route %s in kernel: %s", prefixString, otThreadErrorToString(error));
        }
        else
        {
            sAddedOmrRoutes[i] = sAddedOmrRoutes[sAddedOmrRoutesNum - 1];
            --sAddedOmrRoutesNum;
            --i;
            LogInfo("Successfully deleted an OMR route %s in kernel", prefixString);
        }
    }

    // Add kernel routes for OMR prefixes in Network Data
    while (otNetDataGetNextOnMeshPrefix(aInstance, &iterator, &config) == OT_ERROR_NONE)
    {
        if (HasAddedOmrRoute(config.mPrefix) || !ShouldInstallOmrRoute(aInstance, config.mPrefix))
        {
            continue;
        }

        otIp6PrefixToString(&config.mPrefix, prefixString, sizeof(prefixString));
        if ((error = AddOmrRoute(config.mPrefix)) != OT_ERROR_NONE)
        {
            LogWarn("Failed to add an OMR route %s in kernel: %s", prefixString, otThreadErrorToString(error));
        }
        else
        {
            sAddedOmrRoutes[sAddedOmrRoutesNum++] = config.mPrefix;
            LogInfo("Successfully added an OMR route %s in kernel", prefixString);
        }
    }
}
#endif // OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE

#if OPENTHREAD_POSIX_CONFIG_INSTALL_EXTERNAL_ROUTES_ENABLE
static bool IsValidExternalRoutePrefix(const otIp6Prefix &aPrefix)
{
    static constexpr otIp6Prefix kNonRoutablePrefixes[] = {
        {{{{0xfe, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}}}, 10},
        {{{{0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}}}, 8},
        {{{{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01}}}, 128},
        {{{{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}}}, 128},
        {{{{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00}}}, 96},
    };

    bool valid = false;

    VerifyOrExit(aPrefix.mLength <= OT_IP6_ADDRESS_BITSIZE);

    if (aPrefix.mLength == 0)
    {
        ExitNow(valid = true);
    }

    for (const otIp6Prefix &prefix : kNonRoutablePrefixes)
    {
        VerifyOrExit(!DoIp6PrefixesOverlap(aPrefix, prefix));
    }

    valid = true;

exit:
    return valid;
}

static bool ShouldInstallExternalRoute(otInstance *aInstance, const otIp6Prefix &aPrefix)
{
    return IsValidExternalRoutePrefix(aPrefix) && !IsCoveredByMeshLocalPrefix(aInstance, aPrefix);
}

static otError AddExternalRoute(const otIp6Prefix &aPrefix)
{
    otError error;

    VerifyOrExit(sAddedExternalRoutesNum < kMaxExternalRoutesNum, error = OT_ERROR_NO_BUFS);

    error = AddRoute(aPrefix, kExternalRoutePriority);
exit:
    return error;
}

bool HasExternalRouteInNetData(otInstance *aInstance, const otIp6Prefix &aExternalRoute)
{
    otNetworkDataIterator iterator = OT_NETWORK_DATA_ITERATOR_INIT;
    otExternalRouteConfig config;
    bool                  found = false;

    while (otNetDataGetNextRoute(aInstance, &iterator, &config) == OT_ERROR_NONE)
    {
        if (otIp6ArePrefixesEqual(&config.mPrefix, &aExternalRoute))
        {
            found = true;
            break;
        }
    }
    return found;
}

bool HasAddedExternalRoute(const otIp6Prefix &aExternalRoute)
{
    bool found = false;

    for (uint8_t i = 0; i < sAddedExternalRoutesNum; ++i)
    {
        if (otIp6ArePrefixesEqual(&sAddedExternalRoutes[i], &aExternalRoute))
        {
            found = true;
            break;
        }
    }
    return found;
}

static void UpdateExternalRoutes(otInstance *aInstance)
{
    otError               error;
    otNetworkDataIterator iterator = OT_NETWORK_DATA_ITERATOR_INIT;
    otExternalRouteConfig config;
    char                  prefixString[OT_IP6_PREFIX_STRING_SIZE];

    for (int i = 0; i < static_cast<int>(sAddedExternalRoutesNum); ++i)
    {
        if (HasExternalRouteInNetData(aInstance, sAddedExternalRoutes[i]) &&
            ShouldInstallExternalRoute(aInstance, sAddedExternalRoutes[i]))
        {
            continue;
        }

        otIp6PrefixToString(&sAddedExternalRoutes[i], prefixString, sizeof(prefixString));
        if ((error = DeleteRoute(sAddedExternalRoutes[i])) != OT_ERROR_NONE)
        {
            LogWarn("Failed to delete an external route %s in kernel: %s", prefixString, otThreadErrorToString(error));
        }
        else
        {
            sAddedExternalRoutes[i] = sAddedExternalRoutes[sAddedExternalRoutesNum - 1];
            --sAddedExternalRoutesNum;
            --i;
            LogWarn("Successfully deleted an external route %s in kernel", prefixString);
        }
    }

    while (otNetDataGetNextRoute(aInstance, &iterator, &config) == OT_ERROR_NONE)
    {
        if (config.mRloc16 == otThreadGetRloc16(aInstance) || HasAddedExternalRoute(config.mPrefix) ||
            !ShouldInstallExternalRoute(aInstance, config.mPrefix))
        {
            continue;
        }
        VerifyOrExit(sAddedExternalRoutesNum < kMaxExternalRoutesNum,
                     LogWarn("No buffer to add more external routes in kernel"));

        otIp6PrefixToString(&config.mPrefix, prefixString, sizeof(prefixString));
        if ((error = AddExternalRoute(config.mPrefix)) != OT_ERROR_NONE)
        {
            LogWarn("Failed to add an external route %s in kernel: %s", prefixString, otThreadErrorToString(error));
        }
        else
        {
            sAddedExternalRoutes[sAddedExternalRoutesNum++] = config.mPrefix;
            LogWarn("Successfully added an external route %s in kernel", prefixString);
        }
    }
exit:
    return;
}
#endif // OPENTHREAD_POSIX_CONFIG_INSTALL_EXTERNAL_ROUTES_ENABLE

#ifdef __linux__
#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
static otError AddIp4Route(const otIp4Cidr &aIp4Cidr, uint32_t aPriority)
{
    return AddRoute(aIp4Cidr.mAddress.mFields.m8, aIp4Cidr.mLength, aPriority);
}

static otError DeleteIp4Route(const otIp4Cidr &aIp4Cidr)
{
    return DeleteRoute(aIp4Cidr.mAddress.mFields.m8, aIp4Cidr.mLength);
}
#endif
#endif // __linux__

static void processAddressChange(const otIp6AddressInfo *aAddressInfo, bool aIsAdded, void *aContext)
{
    if (aAddressInfo->mAddress->mFields.m8[0] == 0xff)
    {
        UpdateMulticast(static_cast<otInstance *>(aContext), *aAddressInfo->mAddress, aIsAdded);
    }
    else
    {
        UpdateUnicast(static_cast<otInstance *>(aContext), *aAddressInfo, aIsAdded);
    }
}

#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE

static otIp4Cidr   sActiveNat64Cidr;
static otIp6Prefix sActiveNat64Ip6Prefix;
static bool        sIsNat64Ip4RouteAdded = false;
static bool        sIsNat64Ip6RouteAdded = false;

static constexpr uint32_t kNat64RoutePriority = 100; // Priority for route to NAT64 CIDR, 100 means a high priority.

static bool isSameIp4Cidr(const otIp4Cidr &aCidr1, const otIp4Cidr &aCidr2)
{
    bool res = true;

    VerifyOrExit(aCidr1.mLength == aCidr2.mLength, res = false);
    VerifyOrExit(aCidr1.mLength > 0);

    // The higher (32 - length) bits must be the same, host bits are ignored.
    VerifyOrExit(((ntohl(aCidr1.mAddress.mFields.m32) ^ ntohl(aCidr2.mAddress.mFields.m32)) >> (32 - aCidr1.mLength)) ==
                     0,
                 res = false);

exit:
    return res;
}

static void addNat64Routes(void)
{
    otError error;

    if (!sIsNat64Ip4RouteAdded && sActiveNat64Cidr.mLength > 0)
    {
        if ((error = AddIp4Route(sActiveNat64Cidr, kNat64RoutePriority)) != OT_ERROR_NONE)
        {
            LogWarn("failed to add route for NAT64 CIDR: %s", otThreadErrorToString(error));
        }
        else
        {
            sIsNat64Ip4RouteAdded = true;
            LogInfo("Added route for NAT64 CIDR");
        }
    }

    // Route the NAT64 prefix into the Thread network interface, so that traffic
    // originated by the host to NAT64-synthesized addresses reaches the translator.
    if (!sIsNat64Ip6RouteAdded && sActiveNat64Ip6Prefix.mLength > 0)
    {
        if ((error = AddRoute(sActiveNat64Ip6Prefix, kNat64RoutePriority)) != OT_ERROR_NONE)
        {
            LogWarn("failed to add route for NAT64 prefix: %s", otThreadErrorToString(error));
        }
        else
        {
            sIsNat64Ip6RouteAdded = true;
            LogInfo("Added route for NAT64 prefix");
        }
    }
}

static void deleteNat64Ip4Route(void)
{
    otError error;

    VerifyOrExit(sIsNat64Ip4RouteAdded);

    if ((error = DeleteIp4Route(sActiveNat64Cidr)) != OT_ERROR_NONE)
    {
        LogWarn("failed to delete route for NAT64 CIDR: %s", otThreadErrorToString(error));
    }
    else
    {
        LogInfo("Deleted route for NAT64 CIDR");
    }

    sIsNat64Ip4RouteAdded = false;

exit:
    return;
}

static void deleteNat64Ip6Route(void)
{
    otError error;

    VerifyOrExit(sIsNat64Ip6RouteAdded);

    if ((error = DeleteRoute(sActiveNat64Ip6Prefix)) != OT_ERROR_NONE)
    {
        LogWarn("failed to delete route for NAT64 prefix: %s", otThreadErrorToString(error));
    }
    else
    {
        LogInfo("Deleted route for NAT64 prefix");
    }

    sIsNat64Ip6RouteAdded = false;

exit:
    return;
}

static void processNat64StateChange(void)
{
    otIp4Cidr   translatorCidr;
    otIp6Prefix translatorIp6Prefix;

    if (otNat64GetCidr(gInstance, &translatorCidr) != OT_ERROR_NONE)
    {
        memset(&translatorCidr, 0, sizeof(translatorCidr));
    }

    if (!isSameIp4Cidr(translatorCidr, sActiveNat64Cidr)) // Someone sets a new CIDR for NAT64.
    {
        char cidrString[OT_IP4_CIDR_STRING_SIZE];

        deleteNat64Ip4Route(); // Delete the route of the previous CIDR, if any.
        sActiveNat64Cidr = translatorCidr;

        otIp4CidrToString(&sActiveNat64Cidr, cidrString, sizeof(cidrString));
        LogInfo("NAT64 CIDR updated to %s.", cidrString);
    }

    if (otNat64GetIp6Prefix(gInstance, &translatorIp6Prefix) != OT_ERROR_NONE)
    {
        memset(&translatorIp6Prefix, 0, sizeof(translatorIp6Prefix));
    }

    if (!otIp6ArePrefixesEqual(&translatorIp6Prefix, &sActiveNat64Ip6Prefix)) // The NAT64 prefix changed.
    {
        char prefixString[OT_IP6_PREFIX_STRING_SIZE];

        deleteNat64Ip6Route(); // Delete the route of the previous prefix, if any.
        sActiveNat64Ip6Prefix = translatorIp6Prefix;

        otIp6PrefixToString(&sActiveNat64Ip6Prefix, prefixString, sizeof(prefixString));
        LogInfo("NAT64 prefix updated to %s.", prefixString);
    }

    if (otNat64GetTranslatorState(gInstance) == OT_NAT64_STATE_ACTIVE)
    {
        addNat64Routes();
    }
    else // Translator is not active.
    {
        deleteNat64Ip4Route();
        deleteNat64Ip6Route();
    }
}

// The instance is finalized without a translator state change, so the routes (and the address the BSD tunnel
// carries for the CIDR route) would outlive it on a persistent interface, and the bookkeeping would carry over to
// the next instance in this process. Runs from platformNetifTearDown, while the interface and the routing socket
// are still open.
static void nat64Deinit(void)
{
    deleteNat64Ip4Route();
    deleteNat64Ip6Route();
    sActiveNat64Cidr      = {};
    sActiveNat64Ip6Prefix = {};
}
#endif // OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE

void platformNetifUpdateOmrRoutes(otInstance *aInstance)
{
#if OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE
    if (aInstance != nullptr)
    {
        UpdateOmrRoutes(aInstance);
    }
#else
    OT_UNUSED_VARIABLE(aInstance);
#endif
}

void platformNetifStateChange(otInstance *aInstance, otChangedFlags aFlags)
{
    if (OT_CHANGED_THREAD_NETIF_STATE & aFlags)
    {
#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
        bool isSyncingFromHost = sIsSyncingFromHost;

        sIsSyncingFromHost = false;

        // The host set the link state and OpenThread followed it; the host may have changed it again
        // since, and `UpdateLink()` would then undo that with the state OpenThread took from it. Unless
        // OpenThread was set back before this notification (the notifier emits once for both changes):
        // then the host's interface follows OpenThread, as always.
        if (!isSyncingFromHost || (otIp6IsEnabled(aInstance) != sIsHostNetifUp))
#endif
        {
            UpdateLink(aInstance);
        }
    }
#ifdef __linux__
    if ((OT_CHANGED_THREAD_NETIF_STATE | OT_CHANGED_THREAD_ML_ADDR) & aFlags)
    {
        UpdateAddressLabels(aInstance);
    }
#endif
#if OPENTHREAD_POSIX_CONFIG_INSTALL_OMR_ROUTES_ENABLE
    if ((OT_CHANGED_THREAD_NETDATA | OT_CHANGED_THREAD_ML_ADDR | OT_CHANGED_THREAD_EXT_PANID) & aFlags)
    {
        UpdateOmrRoutes(aInstance);
    }
#endif
#if OPENTHREAD_POSIX_CONFIG_INSTALL_EXTERNAL_ROUTES_ENABLE
    if ((OT_CHANGED_THREAD_NETDATA | OT_CHANGED_THREAD_ML_ADDR) & aFlags)
    {
        UpdateExternalRoutes(aInstance);
    }
#endif
#if OPENTHREAD_POSIX_CONFIG_FIREWALL_ENABLE
    if (OT_CHANGED_THREAD_NETDATA & aFlags)
    {
        ot::Posix::UpdateIpSets(aInstance);
    }
#endif
#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
    if ((OT_CHANGED_NAT64_TRANSLATOR_STATE | OT_CHANGED_THREAD_NETIF_STATE) & aFlags)
    {
        processNat64StateChange();
    }
#endif
}

#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE ||                                                    \
    (OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE && OPENTHREAD_CONFIG_BORDER_ROUTING_DHCP6_PD_ENABLE && \
     !OPENTHREAD_CONFIG_BORDER_ROUTING_DHCP6_PD_CLIENT_ENABLE)
static constexpr uint8_t kIpVersion4 = 4;
static constexpr uint8_t kIpVersion6 = 6;

static uint8_t getIpVersion(const uint8_t *data)
{
    assert(data != nullptr);

    // Mute compiler warnings.
    OT_UNUSED_VARIABLE(kIpVersion4);
    OT_UNUSED_VARIABLE(kIpVersion6);

    return (static_cast<uint8_t>(data[0]) >> 4) & 0x0F;
}
#endif

static void processReceive(otMessage *aMessage, void *aContext)
{
    OT_UNUSED_VARIABLE(aContext);

    char     packet[kMaxIp6Size + 4];
    otError  error     = OT_ERROR_NONE;
    uint16_t length    = otMessageGetLength(aMessage);
    size_t   offset    = 0;
    uint16_t maxLength = sizeof(packet) - 4;
#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
    // BSD tunnel drivers use (for legacy reasons) a 4-byte header to determine the address family of the packet
    offset += 4;
#endif

    assert(gInstance == aContext);
    assert(length <= kMaxIp6Size);

    VerifyOrExit(sTunFd > 0);

    VerifyOrExit(otMessageRead(aMessage, 0, &packet[offset], maxLength) == length, error = OT_ERROR_NO_BUFS);

#if OPENTHREAD_POSIX_LOG_TUN_PACKETS
    LogInfo("Packet from NCP (%u bytes)", static_cast<uint16_t>(length));
    otDumpInfoPlat("", &packet[offset], length);
#endif

#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
    {
        // The header names the address family of the datagram; the NAT64 translator's are IPv4.
        uint32_t family = PF_INET6;

#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
        if ((length > 0) && (getIpVersion(reinterpret_cast<uint8_t *>(&packet[offset])) == kIpVersion4))
        {
            family = PF_INET;
        }
#endif

        packet[0] = 0;
        packet[1] = 0;
        packet[2] = static_cast<char>((family >> 8) & 0xFF);
        packet[3] = static_cast<char>((family >> 0) & 0xFF);
        length += 4;
    }
#endif

    VerifyOrExit(write(sTunFd, packet, length) == length, perror("write"); error = OT_ERROR_FAILED);

exit:
    otMessageFree(aMessage);

    if (error != OT_ERROR_NONE)
    {
        LogWarn("Failed to receive, error:%s", otThreadErrorToString(error));
    }
}

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE && OPENTHREAD_CONFIG_BORDER_ROUTING_DHCP6_PD_ENABLE && \
    !OPENTHREAD_CONFIG_BORDER_ROUTING_DHCP6_PD_CLIENT_ENABLE

/**
 * Returns nullptr if data does not point to a valid ICMPv6 RA message.
 */
static const uint8_t *getIcmp6RaMessage(const uint8_t *data, ssize_t length)
{
    const uint8_t *ret = nullptr;
    otIcmp6Header  icmpHeader;

    VerifyOrExit(length >= OT_IP6_HEADER_SIZE + OT_ICMP6_ROUTER_ADVERT_MIN_SIZE);
    VerifyOrExit(getIpVersion(data) == kIpVersion6);
    VerifyOrExit(data[OT_IP6_HEADER_PROTO_OFFSET] == OT_IP6_PROTO_ICMP6);

    ret = data + OT_IP6_HEADER_SIZE;
    memcpy(&icmpHeader, ret, sizeof(icmpHeader));
    VerifyOrExit(icmpHeader.mType == OT_ICMP6_TYPE_ROUTER_ADVERT, ret = nullptr);
    VerifyOrExit(icmpHeader.mCode == 0, ret = nullptr);

exit:
    return ret;
}

/**
 * Returns false if the message is not an ICMPv6 RA message.
 */
static otError tryProcessIcmp6RaMessage(otInstance *aInstance, const uint8_t *data, ssize_t length)
{
    otError        error = OT_ERROR_NONE;
    const uint8_t *ra    = getIcmp6RaMessage(data, length);
    ssize_t        raLength;

    VerifyOrExit(ra != nullptr, error = OT_ERROR_INVALID_ARGS);

#if OPENTHREAD_POSIX_LOG_TUN_PACKETS
    LogInfo("RA to BorderRouting (%hu bytes)", static_cast<uint16_t>(length));
    otDumpInfoPlat("", data, static_cast<size_t>(length));
#endif

    raLength = length - (ra - data);
    otPlatBorderRoutingProcessIcmp6Ra(aInstance, ra, raLength);

exit:
    return error;
}
#endif // OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE && OPENTHREAD_CONFIG_BORDER_ROUTING_DHCP6_PD_ENABLE && ...

#ifdef __linux__
/**
 * Returns whether the address is a required anycast address (RFC2373, 2.6.1).
 */
static bool isRequiredAnycast(const uint8_t *aAddress, uint8_t aPrefixLength)
{
    bool    isRequiredAnycast = false;
    uint8_t firstBytePos      = aPrefixLength / 8;
    uint8_t remainingBits     = aPrefixLength % 8;

    if (aPrefixLength == OT_IP6_ADDRESS_BITSIZE)
    {
        ExitNow();
    }

    if (remainingBits != 0)
    {
        if ((aAddress[firstBytePos] & ((1 << remainingBits) - 1)) != 0)
        {
            ExitNow();
        }
        firstBytePos++;
    }

    for (int i = firstBytePos; i < OT_IP6_ADDRESS_SIZE; ++i)
    {
        if (aAddress[i] != 0)
        {
            ExitNow();
        }
    }

    isRequiredAnycast = true;

exit:
    return isRequiredAnycast;
}
#endif // __linux__

#if defined(__APPLE__) && (OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_UTUN)
/**
 * Handles packets that the macOS kernel routes to one of the utun interface's own unicast addresses.
 *
 * When an IPv6 address is assigned to a macOS utun interface, XNU installs a /128 host route via lo0 whose
 * rt_ifa references the utun address. During ip6_output, XNU skips software UDP/TCP checksum calculation
 * because lo0 advertises checksum offload, and nd6_output then redirects the packet to dlil_output(utun)
 * instead of lo0. Complete the transport checksum here, and when platform UDP sockets are used, inject the
 * packet back into utun so the host IPv6 stack delivers it locally (matching Linux loopback behavior).
 */
static bool tryProcessMacosUtunLoopback(otInstance *aInstance, char *aPacket, size_t aOffset, ssize_t aLength)
{
    bool         handled = false;
    uint8_t     *ip6Packet;
    otIp6Address dstAddr;

    VerifyOrExit(aLength >= OT_IP6_HEADER_SIZE);

    ip6Packet = reinterpret_cast<uint8_t *>(&aPacket[aOffset]);
    VerifyOrExit((ip6Packet[0] >> 4) == 6);
    VerifyOrExit(ip6Packet[kIp6HopLimitOffset] > 0);

    ReadIp6AddressFrom(&ip6Packet[kIp6DestinationOffset], dstAddr);
    VerifyOrExit(!IsIp6AddressMulticast(dstAddr) && otIp6HasUnicastAddress(aInstance, &dstAddr));

    UpdateIp6TransportChecksum(ip6Packet, static_cast<size_t>(aLength));

#if OPENTHREAD_CONFIG_PLATFORM_UDP_ENABLE
    if (aOffset == 4)
    {
        ssize_t totalLength = aLength + 4;

        aPacket[0] = 0;
        aPacket[1] = 0;
        aPacket[2] = (PF_INET6 >> 8) & 0xff;
        aPacket[3] = (PF_INET6 >> 0) & 0xff;

        if (write(sTunFd, aPacket, static_cast<size_t>(totalLength)) != totalLength)
        {
            LogWarn("Failed to loop back packet on %s: %s", gNetifName, strerror(errno));
        }

        handled = true;
    }
#endif

exit:
    return handled;
}
#endif // defined(__APPLE__) && (OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_UTUN)

static void processTransmit(otInstance *aInstance)
{
    otMessage *message = nullptr;
    ssize_t    rval;
#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
    char packet[kMaxIp6Size + 4]; // the tunnel header (below) is not part of the datagram
#else
    char packet[kMaxIp6Size];
#endif
    otError error  = OT_ERROR_NONE;
    size_t  offset = 0;
#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
    bool isIp4 = false;
#endif

    assert(gInstance == aInstance);

    rval = read(sTunFd, packet, sizeof(packet));
    VerifyOrExit(rval > 0, error = OT_ERROR_FAILED);

#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
    // BSD tunnel drivers have (for legacy reasons), may have a 4-byte header on them
    if ((rval >= 4) && (packet[0] == 0) && (packet[1] == 0))
    {
        rval -= 4;
        offset = 4;
    }
#endif

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE && OPENTHREAD_CONFIG_BORDER_ROUTING_DHCP6_PD_ENABLE && \
    !OPENTHREAD_CONFIG_BORDER_ROUTING_DHCP6_PD_CLIENT_ENABLE
    if (tryProcessIcmp6RaMessage(aInstance, reinterpret_cast<uint8_t *>(&packet[offset]), rval) == OT_ERROR_NONE)
    {
        ExitNow();
    }
#endif

#if defined(__APPLE__) && (OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_UTUN)
    if (tryProcessMacosUtunLoopback(aInstance, packet, offset, rval))
    {
        ExitNow();
    }
#endif

    {
        otMessageSettings settings;

        settings.mLinkSecurityEnabled = (otThreadGetDeviceRole(aInstance) != OT_DEVICE_ROLE_DISABLED);
        settings.mPriority            = OT_MESSAGE_PRIORITY_LOW;
#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
        isIp4   = (getIpVersion(reinterpret_cast<uint8_t *>(&packet[offset])) == kIpVersion4);
        message = isIp4 ? otIp4NewMessage(aInstance, &settings) : otIp6NewMessage(aInstance, &settings);
#else
        message = otIp6NewMessage(aInstance, &settings);
#endif
        VerifyOrExit(message != nullptr, error = OT_ERROR_NO_BUFS);
        otMessageSetOrigin(message, OT_MESSAGE_ORIGIN_HOST_UNTRUSTED);
    }

#if OPENTHREAD_POSIX_LOG_TUN_PACKETS
    LogInfo("Packet to NCP (%hu bytes)", static_cast<uint16_t>(rval));
    otDumpInfoPlat("", &packet[offset], static_cast<size_t>(rval));
#endif

    SuccessOrExit(error = otMessageAppend(message, &packet[offset], static_cast<uint16_t>(rval)));

#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
    error = isIp4 ? otNat64Send(aInstance, message) : otIp6Send(aInstance, message);
#else
    error = otIp6Send(aInstance, message);
#endif
    message = nullptr;

exit:
    if (message != nullptr)
    {
        otMessageFree(message);
    }

    if (error != OT_ERROR_NONE)
    {
        if (error == OT_ERROR_DROP)
        {
            LogInfo("Message dropped by Thread");
        }
        else
        {
            LogWarn("Failed to transmit, error:%s", otThreadErrorToString(error));
        }
    }
}

static void logAddrEvent(bool isAdd, const otIp6Address &aAddress, otError error)
{
    OT_UNUSED_VARIABLE(aAddress);

    if ((error == OT_ERROR_NONE) || ((isAdd) && (error == OT_ERROR_ALREADY || error == OT_ERROR_REJECTED)) ||
        ((!isAdd) && (error == OT_ERROR_NOT_FOUND || error == OT_ERROR_REJECTED)))
    {
        LogInfo("%s [%s] %s%s", isAdd ? "ADD" : "DEL", IsIp6AddressMulticast(aAddress) ? "M" : "U",
                Ip6AddressString(&aAddress).AsCString(),
                error == OT_ERROR_ALREADY     ? " (already subscribed, ignored)"
                : error == OT_ERROR_REJECTED  ? " (rejected)"
                : error == OT_ERROR_NOT_FOUND ? " (not found, ignored)"
                                              : "");
    }
    else
    {
        LogWarn("%s [%s] %s failed (%s)", isAdd ? "ADD" : "DEL", IsIp6AddressMulticast(aAddress) ? "M" : "U",
                Ip6AddressString(&aAddress).AsCString(), otThreadErrorToString(error));
    }
}

#ifdef __linux__

static void processNetifAddrEvent(otInstance *aInstance, struct nlmsghdr *aNetlinkMessage)
{
    struct ifaddrmsg   *ifaddr = reinterpret_cast<struct ifaddrmsg *>(NLMSG_DATA(aNetlinkMessage));
    int                 rtaLength;
    otError             error = OT_ERROR_NONE;
    struct sockaddr_in6 addr6;

    // verify that the message length (aNetlinkMessage->nlmsg_len) is at least large enough to contain the ifaddrmsg
    // header before accessing its fields or calculating the payload length.
    VerifyOrExit(aNetlinkMessage->nlmsg_len >= NLMSG_LENGTH(sizeof(struct ifaddrmsg)));

    VerifyOrExit(ifaddr->ifa_index == static_cast<unsigned int>(gNetifIndex) && ifaddr->ifa_family == AF_INET6);

    // Use a signed remaining length as required by RTA_OK / RTA_NEXT.
    rtaLength = static_cast<int>(IFA_PAYLOAD(aNetlinkMessage));

    for (struct rtattr *rta = reinterpret_cast<struct rtattr *>(IFA_RTA(ifaddr)); RTA_OK(rta, rtaLength);
         rta                = RTA_NEXT(rta, rtaLength))
    {
        switch (rta->rta_type)
        {
        case IFA_ADDRESS:
        case IFA_LOCAL:
        case IFA_BROADCAST:
        case IFA_ANYCAST:
        case IFA_MULTICAST:
        {
            otIp6Address addr;

            ReadIp6AddressFrom(RTA_DATA(rta), addr);

            memset(&addr6, 0, sizeof(addr6));
            addr6.sin6_family = AF_INET6;
            memcpy(&addr6.sin6_addr, RTA_DATA(rta), sizeof(addr6.sin6_addr));

            // Linux allows adding an IPv6 required anycast address to an interface,
            // which blocks openthread deriving an address by SLAAC and will cause routing issues.
            // Ignore the required anycast addresses here to allow OpenThread stack generate one when necessary,
            // and Linux will prefer the non-required anycast address on the interface.
            if (isRequiredAnycast(addr.mFields.m8, ifaddr->ifa_prefixlen))
            {
                continue;
            }

            if (aNetlinkMessage->nlmsg_type == RTM_NEWADDR)
            {
                if (!IsIp6AddressMulticast(addr))
                {
                    otNetifAddress netAddr;

                    // An address the host added is usable, as one added with `ipaddr add` is, and preferred
                    // unless the kernel reports it tentative or deprecated (it reports again when that changes).
                    memset(&netAddr, 0, sizeof(netAddr));
                    netAddr.mAddress       = addr;
                    netAddr.mPrefixLength  = ifaddr->ifa_prefixlen;
                    netAddr.mPreferred     = ((ifaddr->ifa_flags & (IFA_F_TENTATIVE | IFA_F_DEPRECATED)) == 0);
                    netAddr.mValid         = true;
                    netAddr.mAddressOrigin = OT_ADDRESS_ORIGIN_MANUAL;

                    error = otIp6AddUnicastAddress(aInstance, &netAddr);
                    error = (error == OT_ERROR_INVALID_ARGS) ? OT_ERROR_NONE : error;
                }
                else
                {
                    error = otIp6SubscribeMulticastAddress(aInstance, &addr);
                }

                logAddrEvent(/* isAdd */ true, addr, error);

                if (error == OT_ERROR_ALREADY || error == OT_ERROR_REJECTED)
                {
                    error = OT_ERROR_NONE;
                }

                SuccessOrExit(error);
            }
            else if (aNetlinkMessage->nlmsg_type == RTM_DELADDR)
            {
                if (!IsIp6AddressMulticast(addr))
                {
                    error = otIp6RemoveUnicastAddress(aInstance, &addr);
                }
                else
                {
                    error = otIp6UnsubscribeMulticastAddress(aInstance, &addr);
                }

                logAddrEvent(/* isAdd */ false, addr, error);

                if (error == OT_ERROR_NOT_FOUND || error == OT_ERROR_REJECTED)
                {
                    error = OT_ERROR_NONE;
                }

                SuccessOrExit(error);
            }
            else
            {
                continue;
            }
            break;
        }

        default:
            LogDebg("Unexpected address type (%d).", (int)rta->rta_type);
            break;
        }
    }

exit:
    if (error != OT_ERROR_NONE)
    {
        LogWarn("Failed to process event, error:%s", otThreadErrorToString(error));
    }
}

static void processNetifLinkEvent(otInstance *aInstance, struct nlmsghdr *aNetlinkMessage)
{
    struct ifinfomsg *ifinfo = reinterpret_cast<struct ifinfomsg *>(NLMSG_DATA(aNetlinkMessage));
    otError           error  = OT_ERROR_NONE;
    bool              isUp;

    VerifyOrExit(ifinfo->ifi_index == static_cast<int>(gNetifIndex) && (ifinfo->ifi_change & IFF_UP));

    isUp = ((ifinfo->ifi_flags & IFF_UP) != 0);

    LogInfo("Host netif is %s", isUp ? "up" : "down");

#if defined(RTM_NEWLINK) && defined(RTM_DELLINK)
    if (sIsSyncingState)
    {
        VerifyOrExit(isUp == otIp6IsEnabled(aInstance),
                     LogWarn("Host netif state notification is unexpected (ignore)"));
        sIsSyncingState = false;
    }
    else
#endif
        if (isUp != otIp6IsEnabled(aInstance))
    {
        SuccessOrExit(error = otIp6SetEnabled(aInstance, isUp));
        LogInfo("Succeeded to sync netif state with host");
    }

#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
    if (isUp)
    {
        if (otNat64GetTranslatorState(gInstance) == OT_NAT64_STATE_ACTIVE)
        {
            // Recover the NAT64 routes. This is a no-op for routes that are
            // already installed.
            addNat64Routes();
        }
    }
    else
    {
        // The kernel removes the routes of an interface that goes down, so
        // track them as no longer installed without issuing netlink requests.
        sIsNat64Ip4RouteAdded = false;
        sIsNat64Ip6RouteAdded = false;
    }
#endif

exit:
    if (error != OT_ERROR_NONE)
    {
        LogWarn("Failed to sync netif state with host: %s", otThreadErrorToString(error));
    }
}
#endif // __linux__

#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)

#if defined(__FreeBSD__)
#define ROUNDUP(a) ((a) > 0 ? (1 + (((a) - 1) | (sizeof(uint32_t) - 1))) : sizeof(uint32_t))
#endif

#if defined(__APPLE__)
#define ROUNDUP(a) ((a) > 0 ? (1 + (((a) - 1) | (sizeof(uint32_t) - 1))) : sizeof(uint32_t))
#define DARWIN_SA_SIZE(sa) ROUNDUP(sa->sa_len)
#define SA_SIZE(sa) DARWIN_SA_SIZE(sa)
#endif

#if defined(__NetBSD__)
#define RT_ROUNDUP2(a, n) ((a) > 0 ? (1 + (((a) - 1U) | ((n) - 1))) : (n))
#define RT_ROUNDUP(a) RT_ROUNDUP2((a), sizeof(uint64_t))
#define SA_SIZE(sa) RT_ROUNDUP(sa->sa_len)
#endif

// The multicast groups a BSD kernel joins on its own for every IPv6 interface and address: the node-local
// all-nodes group, the solicited-node group of each unicast address and the node information group
// (RFC 4620). The host's applications did not ask for them, and each would take one of OpenThread's
// external multicast slots. Linux never reports them for a tun interface: without ARP it joins no
// solicited-node group, and MLD does not report ff01::/16.
static bool IsKernelJoinedMulticastGroup(const struct in6_addr &aAddress)
{
    static const uint8_t kSolicitedNodePrefix[] = {0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01, 0xff};
    static const uint8_t kNodeInfoPrefix[]      = {0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x02, 0xff};

    return IN6_IS_ADDR_MC_NODELOCAL(&aAddress) ||
           (memcmp(aAddress.s6_addr, kSolicitedNodePrefix, sizeof(kSolicitedNodePrefix)) == 0) ||
           (memcmp(aAddress.s6_addr, kNodeInfoPrefix, sizeof(kNodeInfoPrefix)) == 0);
}

static void processNetifAddrEvent(otInstance *aInstance, struct rt_msghdr *rtm)
{
    otError            error;
    struct ifa_msghdr *ifam;
#ifdef RTM_NEWMADDR
    struct ifma_msghdr *ifmam;
#endif
    struct sockaddr_in6 addr6;
    struct sockaddr_in6 netmask;
    uint8_t            *addrbuf;
    unsigned int        addrmask = 0;
    unsigned int        i;
    struct sockaddr    *sa;
    bool                isLinkLocal;

    memset(&addr6, 0, sizeof(addr6));
    memset(&netmask, 0, sizeof(netmask));

    if ((rtm->rtm_type == RTM_NEWADDR) || (rtm->rtm_type == RTM_DELADDR))
    {
        ifam = reinterpret_cast<struct ifa_msghdr *>(rtm);

        VerifyOrExit(ifam->ifam_index == static_cast<unsigned int>(gNetifIndex));

        addrbuf  = reinterpret_cast<uint8_t *>(&ifam[1]);
        addrmask = static_cast<unsigned int>(ifam->ifam_addrs);
    }
#ifdef RTM_NEWMADDR
    else if ((rtm->rtm_type == RTM_NEWMADDR) || (rtm->rtm_type == RTM_DELMADDR))
    {
        ifmam = reinterpret_cast<struct ifma_msghdr *>(rtm);

        VerifyOrExit(ifmam->ifmam_index == static_cast<unsigned int>(gNetifIndex));

        addrbuf  = reinterpret_cast<uint8_t *>(&ifmam[1]);
        addrmask = static_cast<unsigned int>(ifmam->ifmam_addrs);
    }
#endif

    if (addrmask != 0)
    {
        // The addresses end with the message; `rtm_msglen` was checked against the bytes received.
        const uint8_t *end = reinterpret_cast<const uint8_t *>(rtm) + rtm->rtm_msglen;

        for (i = 0; i < RTAX_MAX; i++)
        {
            unsigned int mask = (addrmask & (1 << i));
            if (mask)
            {
                // XNU does not pad the last address into `rtm_msglen`, and the zero-length broadcast
                // address of a point-to-point interface can end the message exactly here.
                if (addrbuf >= end)
                {
                    break;
                }

                sa = reinterpret_cast<struct sockaddr *>(addrbuf);
                VerifyOrExit(sa->sa_len <= end - addrbuf);

                // A `/0` netmask is trimmed to a `sa_len` of 0, which leaves no family to read.
                if ((sa->sa_len >= sizeof(sa->sa_len) + sizeof(sa->sa_family)) && (sa->sa_family == AF_INET6))
                {
                    // The kernel sends a netmask trimmed to its last non-zero byte.
                    if (i == RTAX_IFA)
                    {
                        memcpy(&addr6, sa, OT_MIN(static_cast<size_t>(sa->sa_len), sizeof(addr6)));
                    }
                    if (i == RTAX_NETMASK)
                    {
                        memcpy(&netmask, sa, OT_MIN(static_cast<size_t>(sa->sa_len), sizeof(netmask)));
                    }
                }
                addrbuf += SA_SIZE(sa);
            }
        }
    }

    if (addr6.sin6_family == AF_INET6)
    {
        otIp6Address addr;

        isLinkLocal = IN6_IS_ADDR_LINKLOCAL(&addr6.sin6_addr);

        // The kernel embeds the interface index in bytes 2 and 3 of link-local addresses and of
        // link-local multicast addresses.
        if (isLinkLocal || IN6_IS_ADDR_MC_LINKLOCAL(&addr6.sin6_addr))
        {
            addr6.sin6_addr.s6_addr[2] = 0;
            addr6.sin6_addr.s6_addr[3] = 0;
        }

        // The groups the kernel joins by itself are not memberships of the host's applications.
        VerifyOrExit(!IsKernelJoinedMulticastGroup(addr6.sin6_addr));

        ReadIp6AddressFrom(&addr6.sin6_addr, addr);

        if (rtm->rtm_type == RTM_NEWADDR
#ifdef RTM_NEWMADDR
            || rtm->rtm_type == RTM_NEWMADDR
#endif
        )
        {
            if (!IsIp6AddressMulticast(addr))
            {
                otNetifAddress netAddr;

                // An address the host added is usable, as one added with `ipaddr add` is; the message
                // carries no address flags, so it is preferred.
                memset(&netAddr, 0, sizeof(netAddr));
                netAddr.mAddress       = addr;
                netAddr.mPrefixLength  = NetmaskToPrefixLength(&netmask);
                netAddr.mPreferred     = true;
                netAddr.mValid         = true;
                netAddr.mAddressOrigin = OT_ADDRESS_ORIGIN_MANUAL;

                if (otIp6HasUnicastAddress(aInstance, &addr))
                {
                    logAddrEvent(/* isAdd */ true, addr, OT_ERROR_ALREADY);
                    error = OT_ERROR_NONE;
                }
                else
                {
                    if (isLinkLocal)
                    {
                        // remove the stack-added link-local address

                        int                 err;
                        struct in6_aliasreq ifr6;
                        char                addressString[INET6_ADDRSTRLEN + 1];

                        OT_UNUSED_VARIABLE(addressString); // if otLog*Plat is disabled, we'll get a warning

                        memset(&ifr6, 0, sizeof(ifr6));
                        strlcpy(ifr6.ifra_name, gNetifName, sizeof(ifr6.ifra_name));
                        ifr6.ifra_addr.sin6_family = AF_INET6;
                        ifr6.ifra_addr.sin6_len    = sizeof(ifr6.ifra_addr);
                        memcpy(&ifr6.ifra_addr.sin6_addr, &addr6.sin6_addr, sizeof(struct in6_addr));
                        ifr6.ifra_prefixmask.sin6_family = AF_INET6;
                        ifr6.ifra_prefixmask.sin6_len    = sizeof(ifr6.ifra_prefixmask);
                        InitNetaskWithPrefixLength(&ifr6.ifra_prefixmask.sin6_addr, netAddr.mPrefixLength);
                        ifr6.ifra_lifetime.ia6t_vltime = ND6_INFINITE_LIFETIME;
                        ifr6.ifra_lifetime.ia6t_pltime = ND6_INFINITE_LIFETIME;

                        err = ioctl(sIpFd, SIOCDIFADDR_IN6, &ifr6);
                        if (err != 0)
                        {
                            LogWarn("Error (%d) removing stack-added link-local address %s", errno,
                                    inet_ntop(AF_INET6, addr6.sin6_addr.s6_addr, addressString, sizeof(addressString)));
                            error = OT_ERROR_FAILED;
                        }
                        else
                        {
                            LogNote("       %s (removed stack-added link-local)",
                                    inet_ntop(AF_INET6, addr6.sin6_addr.s6_addr, addressString, sizeof(addressString)));
                            error = OT_ERROR_NONE;
                        }
                    }
                    else
                    {
                        error = otIp6AddUnicastAddress(aInstance, &netAddr);
                        logAddrEvent(/* isAdd */ true, addr, error);

                        if (error == OT_ERROR_ALREADY)
                        {
                            error = OT_ERROR_NONE;
                        }
                    }
                }
                SuccessOrExit(error);
            }
            else
            {
                error = otIp6SubscribeMulticastAddress(aInstance, &addr);
                logAddrEvent(/* isAdd */ true, addr, error);

                if (error == OT_ERROR_ALREADY || error == OT_ERROR_REJECTED)
                {
                    error = OT_ERROR_NONE;
                }
                SuccessOrExit(error);
            }
        }
        else if (rtm->rtm_type == RTM_DELADDR
#ifdef RTM_DELMADDR
                 || rtm->rtm_type == RTM_DELMADDR
#endif
        )
        {
            if (!IsIp6AddressMulticast(addr))
            {
                error = otIp6RemoveUnicastAddress(aInstance, &addr);
                logAddrEvent(/* isAdd */ false, addr, error);

                if (error == OT_ERROR_NOT_FOUND)
                {
                    error = OT_ERROR_NONE;
                }
            }
            else
            {
                error = otIp6UnsubscribeMulticastAddress(aInstance, &addr);
                logAddrEvent(/* isAdd */ false, addr, error);

                if (error == OT_ERROR_NOT_FOUND)
                {
                    error = OT_ERROR_NONE;
                }
            }

            SuccessOrExit(error);
        }
    }

exit:
    return;
}

// Reads the host's link state and passes a change of it to OpenThread, whose IPv6 follows the host's up
// and down. Called for RTM_IFINFO, and when the routing socket overflowed and may have dropped one.
static void SyncHostNetifState(otInstance *aInstance)
{
    otError      error = OT_ERROR_NONE;
    struct ifreq ifr;
    bool         isUp;

    // RTM_IFINFO is sent for every change of the interface and carries the flags of that moment, so
    // read the flags as they are now and act on a change of the host's link state only (as the Linux
    // handler does with ifi_change): a message queued for another reason cannot then undo a change
    // OpenThread made in the meantime.
    if (!ReadHostNetifFlags(ifr))
    {
        LogWarn("Failed to sync netif state with host: ioctl(SIOCGIFFLAGS): %s", strerror(errno));
        ExitNow();
    }

    isUp = ((ifr.ifr_flags & IFF_UP) != 0);

    VerifyOrExit(isUp != sIsHostNetifUp);
    sIsHostNetifUp = isUp;

    LogInfo("Host netif is %s", isUp ? "up" : "down");

    VerifyOrExit(isUp != otIp6IsEnabled(aInstance));
    sIsSyncingFromHost = true;
    error              = otIp6SetEnabled(aInstance, isUp);
    VerifyOrExit(error == OT_ERROR_NONE, sIsSyncingFromHost = false);
    LogInfo("Succeeded to sync netif state with host");

exit:
    if (error != OT_ERROR_NONE)
    {
        LogWarn("Failed to sync netif state with host: %s", otThreadErrorToString(error));
    }
}

static void processNetifInfoEvent(otInstance *aInstance, struct rt_msghdr *aRtm)
{
    struct if_msghdr *ifm = reinterpret_cast<struct if_msghdr *>(aRtm);

    VerifyOrExit(ifm->ifm_index == static_cast<int>(gNetifIndex));

    SyncHostNetifState(aInstance);

exit:
    return;
}

// The header of a routing socket message depends on its type; the address and
// membership headers are shorter than `struct rt_msghdr`.
static size_t RouteMessageHeaderSize(uint8_t aType)
{
    size_t size;

    switch (aType)
    {
    case RTM_NEWADDR:
    case RTM_DELADDR:
        size = sizeof(struct ifa_msghdr);
        break;

#ifdef RTM_NEWMADDR
    case RTM_NEWMADDR:
    case RTM_DELMADDR:
        size = sizeof(struct ifma_msghdr);
        break;
#endif

    case RTM_IFINFO:
        size = sizeof(struct if_msghdr);
        break;

    default:
        size = sizeof(struct rt_msghdr);
        break;
    }

    return size;
}

#endif

#ifdef __linux__

#define ERR_RTA(errmsg, requestPayloadLength)                                         \
    (reinterpret_cast<const struct rtattr *>(reinterpret_cast<const char *>(errmsg) + \
                                             NLMSG_ALIGN(sizeof(struct nlmsgerr)) +   \
                                             NLMSG_ALIGN(requestPayloadLength)))

// The format of NLMSG_ERROR is described below:
//
// ----------------------------------------------
// | struct nlmsghdr - response header          |
// ----------------------------------------------------------------
// |    int error                               |                 |
// ---------------------------------------------| struct nlmsgerr |
// | struct nlmsghdr - original request header  |                 |
// ----------------------------------------------------------------
// | ** optionally (1) payload of the request   |
// ----------------------------------------------
// | ** optionally (2) extended ACK attrs       |
// ----------------------------------------------
//
static void HandleNetlinkResponse(otInstance *aInstance, struct nlmsghdr *msg)
{
    OT_UNUSED_VARIABLE(aInstance);

    const struct nlmsgerr *err;
    const char            *errorMsg;
    bool                   malformed            = false;
    size_t                 requestPayloadLength = 0;
    uint32_t               requestSeq           = msg->nlmsg_seq;
    PendingNetlinkRequest *pending              = nullptr;
    int                    errCode              = 0;

    if (msg->nlmsg_len < NLMSG_LENGTH(sizeof(struct nlmsgerr)))
    {
        LogWarn("Truncated netlink reply of request#%u", requestSeq);
        ExitNow();
    }

    err     = reinterpret_cast<const nlmsgerr *>(NLMSG_DATA(msg));
    pending = RemovePendingNetlinkRequest(requestSeq);

    if (err->error == 0)
    {
        LogInfo("Succeeded to process request#%u", requestSeq);
        ExitNow();
    }

    // For rtnetlink, `abs(err->error)` maps to values of `errno`.
    // But this is not a requirement in RFC 3549.
    errCode  = abs(err->error);
    errorMsg = strerror(errCode);

    // The payload of the request is omitted if NLM_F_CAPPED is set
    if (!(msg->nlmsg_flags & NLM_F_CAPPED))
    {
        if (err->msg.nlmsg_len < NLMSG_HDRLEN)
        {
            malformed = true;
        }
        else
        {
            requestPayloadLength = NLMSG_PAYLOAD(&err->msg, 0);
        }
    }

    // Only extract inner TLV error if flag is set
    if (!malformed && (msg->nlmsg_flags & NLM_F_ACK_TLVS))
    {
        size_t errPayloadLength = NLMSG_PAYLOAD(msg, sizeof(struct nlmsgerr));

        if (requestPayloadLength > errPayloadLength || errPayloadLength < NLMSG_ALIGN(requestPayloadLength))
        {
            malformed = true;
        }
        else
        {
            // Use a signed remaining length as required by RTA_OK / RTA_NEXT.
            int rtaLength = static_cast<int>(errPayloadLength - NLMSG_ALIGN(requestPayloadLength));

            for (const struct rtattr *rta = ERR_RTA(err, requestPayloadLength); RTA_OK(rta, rtaLength);
                 rta                      = RTA_NEXT(rta, rtaLength))
            {
                if (rta->rta_type == NLMSGERR_ATTR_MSG)
                {
                    const char *attrMsg = reinterpret_cast<const char *>(RTA_DATA(rta));

                    if (memchr(attrMsg, '\0', RTA_PAYLOAD(rta)) != nullptr)
                    {
                        errorMsg = attrMsg;
                    }
                    else
                    {
                        malformed = true;
                    }

                    break;
                }
                else
                {
                    LogDebg("Ignoring netlink response attribute %d (request#%u)", rta->rta_type, requestSeq);
                }
            }
        }
    }

    if (malformed)
    {
        LogWarn("Malformed netlink error reply of request#%u", requestSeq);
    }

    if (pending != nullptr)
    {
        bool isIdempotent = false;

        switch (pending->mType)
        {
        case RTM_NEWADDR:
            isIdempotent = (errCode == EEXIST);
            break;

        case RTM_DELADDR:
            isIdempotent = (errCode == EADDRNOTAVAIL || errCode == ENOENT);
            break;

        case RTM_NEWROUTE:
            isIdempotent = (errCode == EEXIST);
            break;

        case RTM_DELROUTE:
            isIdempotent = (errCode == ESRCH || errCode == ENOENT);
            break;

        case RTM_NEWADDRLABEL:
            isIdempotent = (errCode == EEXIST);
            break;

        case RTM_DELADDRLABEL:
            isIdempotent = (errCode == ENOENT || errCode == ESRCH);
            break;

        default:
            break;
        }

        if (isIdempotent)
        {
            LogInfo("Netlink request#%u (type %u) completed with idempotent code %d (%s), treating as success",
                    requestSeq, pending->mType, errCode, errorMsg);
            ExitNow();
        }

        if ((errCode == EBUSY || errCode == EAGAIN) && pending->mRetryCount < kMaxNetlinkRequestRetries &&
            pending->mPayloadLen >= sizeof(struct nlmsghdr))
        {
            uint32_t         oldSeq = pending->mSeq;
            struct nlmsghdr *reqHdr = reinterpret_cast<struct nlmsghdr *>(pending->mPayload);
            otError          error;

            pending->mRetryCount++;
            pending->mSeq     = ++sNetlinkSequence;
            reqHdr->nlmsg_seq = pending->mSeq;

            LogInfo("Retrying netlink request#%u as #%u (attempt %u/%u) after transient error %d: %s", oldSeq,
                    pending->mSeq, pending->mRetryCount, kMaxNetlinkRequestRetries, errCode, errorMsg);

            error = SendNetlinkMessage(pending->mPayload, pending->mPayloadLen);

            if (error == OT_ERROR_NONE)
            {
                PushPendingNetlinkRequest(*pending);
            }
            else
            {
                LogWarn("Failed to re-send netlink request#%u: %s", pending->mSeq, otThreadErrorToString(error));
            }
            ExitNow();
        }

        LogWarn("Failed to process request#%u (type %u): %s (errno %d)", requestSeq, pending->mType, errorMsg, errCode);

        if (pending->mType == RTM_NEWADDR)
        {
            LogWarn("Host netif failed to configure IPv6 address %s/%u",
                    Ip6AddressString(&pending->mAddress).AsCString(), pending->mPrefixLength);
        }
        else if (pending->mType == RTM_DELADDR)
        {
            LogWarn("Host netif failed to remove IPv6 address %s/%u", Ip6AddressString(&pending->mAddress).AsCString(),
                    pending->mPrefixLength);
        }
    }
    else
    {
        LogWarn("Failed to process request#%u: %s", requestSeq, errorMsg);
    }

exit:
    return;
}

#endif // __linux__

static void processNetlinkEvent(otInstance *aInstance)
{
    const size_t kMaxNetifEvent = 8192;
    ssize_t      length;

    union
    {
#ifdef __linux__
        nlmsghdr nlMsg;
#else
        rt_msghdr rtMsg;
#endif
        char buffer[kMaxNetifEvent];
    } msgBuffer;

    length = recv(sNetlinkFd, msgBuffer.buffer, sizeof(msgBuffer.buffer), 0);

#ifdef __linux__
    constexpr size_t kHeaderSize = sizeof(nlmsghdr);
#else
    // Every routing message begins with rtm_msglen, rtm_version and rtm_type; the rest of
    // the header depends on the type and is checked once the type is known.
    constexpr size_t kHeaderSize =
        sizeof(rt_msghdr::rtm_msglen) + sizeof(rt_msghdr::rtm_version) + sizeof(rt_msghdr::rtm_type);
#endif

    if (length < 0)
    {
        int error = errno;

        VerifyOrExit(error != EAGAIN && error != EWOULDBLOCK && error != EINTR);

        LogWarn("Failed to receive netlink message: %s", strerror(error));
#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
        // `ENOBUFS`: the receive buffer overflowed and messages were dropped, possibly the RTM_IFINFO of a
        // change of the host's link state. Read the state rather than wait for a message that is not
        // coming again (as `InfraNetif::ReceiveRouteMessage()` does for the infrastructure interface).
        if (error == ENOBUFS)
        {
            SyncHostNetifState(aInstance);
        }
#endif
        ExitNow();
    }

    // Ensures the fixed part of the header is received: the netlink header, or the prelude of a routing message.
    if (length < static_cast<ssize_t>(kHeaderSize))
    {
        LogWarn("Unexpected netlink recv() result: %ld", static_cast<long>(length));
        ExitNow();
    }

#ifdef __linux__
    for (struct nlmsghdr *msg = &msgBuffer.nlMsg; ot::Posix::IsNetlinkMessageOk(msg, length);
         msg                  = NLMSG_NEXT(msg, length))
    {
#else
    {
        // BSD sends one message per read to routing socket (see route.c, monitor command)
        struct rt_msghdr *msg;

        msg = &msgBuffer.rtMsg;

        // The message's own length must hold the header of its type and fit in what was received.
        if ((msg->rtm_msglen < RouteMessageHeaderSize(msg->rtm_type)) || (msg->rtm_msglen > length))
        {
            LogWarn("Unexpected routing message length %u for type %u (%ld bytes received)",
                    static_cast<unsigned int>(msg->rtm_msglen), msg->rtm_type, static_cast<long>(length));
            ExitNow();
        }

#define nlmsg_type rtm_type

#endif
        switch (msg->nlmsg_type)
        {
#ifdef __linux__
        case NLMSG_DONE:
            // NLMSG_DONE indicates the end of the netlink message, exits now
            ExitNow();
#endif

        case RTM_NEWADDR:
        case RTM_DELADDR:
            processNetifAddrEvent(aInstance, msg);
            break;

#if defined(RTM_NEWLINK) && defined(RTM_DELLINK)
        case RTM_NEWLINK:
        case RTM_DELLINK:
            processNetifLinkEvent(aInstance, msg);
            break;
#endif

#if defined(RTM_NEWMADDR) && defined(RTM_DELMADDR)
        case RTM_NEWMADDR:
        case RTM_DELMADDR:
            processNetifAddrEvent(aInstance, msg);
            break;
#endif

#ifndef __linux__
        case RTM_IFINFO:
            processNetifInfoEvent(aInstance, msg);
            break;

#else
        case NLMSG_ERROR:
            HandleNetlinkResponse(aInstance, msg);
            break;
#endif

#if defined(ROUTE_FILTER) || defined(RO_MSGFILTER) || defined(__linux__)
        default:
            LogWarn("Unhandled/Unexpected netlink/route message (%d).", (int)msg->nlmsg_type);
            break;
#else
            // this platform doesn't support filtering, so we expect messages of other types...we just ignore them
#endif
        }
    }

exit:
    return;
}

#if OPENTHREAD_POSIX_USE_MLD_MONITOR
static void mldListenerInit(void)
{
    struct ipv6_mreq mreq6;

    sMLDMonitorFd = ot::Posix::SocketWithCloseExec(AF_INET6, SOCK_RAW, IPPROTO_ICMPV6, ot::Posix::kSocketNonBlock);
    VerifyOrDie(sMLDMonitorFd != -1, OT_EXIT_FAILURE);

    mreq6.ipv6mr_interface = gNetifIndex;
    memcpy(&mreq6.ipv6mr_multiaddr, kMLDv2MulticastAddress.mFields.m8, sizeof(kMLDv2MulticastAddress.mFields.m8));

    VerifyOrDie(setsockopt(sMLDMonitorFd, IPPROTO_IPV6, IPV6_JOIN_GROUP, &mreq6, sizeof(mreq6)) == 0, OT_EXIT_FAILURE);
#ifdef __linux__
    VerifyOrDie(setsockopt(sMLDMonitorFd, SOL_SOCKET, SO_BINDTODEVICE, gNetifName,
                           static_cast<socklen_t>(strnlen(gNetifName, IFNAMSIZ))) == 0,
                OT_EXIT_FAILURE);
#endif
}

static void processMLDEvent(otInstance *aInstance)
{
    const size_t        kMaxMLDEvent = 8192;
    uint8_t             buffer[kMaxMLDEvent];
    ssize_t             bufferLen = -1;
    struct sockaddr_in6 srcAddr;
    socklen_t           addrLen  = sizeof(srcAddr);
    bool                fromSelf = false;
    MLDv2Header        *hdr      = reinterpret_cast<MLDv2Header *>(buffer);
    size_t              offset;
    uint8_t             type;
    struct ifaddrs     *ifAddrs = nullptr;
    char                addressString[INET6_ADDRSTRLEN + 1];

    bufferLen = recvfrom(sMLDMonitorFd, buffer, sizeof(buffer), 0, reinterpret_cast<sockaddr *>(&srcAddr), &addrLen);
    VerifyOrExit(bufferLen > 0);

    type = buffer[0];
    VerifyOrExit(type == kICMPv6MLDv2Type && bufferLen >= static_cast<ssize_t>(sizeof(MLDv2Header)));

    // Check whether it is sent by self
    VerifyOrExit(getifaddrs(&ifAddrs) == 0);
    for (struct ifaddrs *ifAddr = ifAddrs; ifAddr != nullptr; ifAddr = ifAddr->ifa_next)
    {
        if (ifAddr->ifa_addr != nullptr && ifAddr->ifa_addr->sa_family == AF_INET6 &&
            strncmp(gNetifName, ifAddr->ifa_name, IFNAMSIZ) == 0)
        {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-align"
            struct sockaddr_in6 *addr6 = reinterpret_cast<struct sockaddr_in6 *>(ifAddr->ifa_addr);
#pragma GCC diagnostic pop

            if (memcmp(&addr6->sin6_addr, &srcAddr.sin6_addr, sizeof(in6_addr)) == 0)
            {
                fromSelf = true;
                break;
            }
        }
    }
    VerifyOrExit(fromSelf);

    hdr    = reinterpret_cast<MLDv2Header *>(buffer);
    offset = sizeof(MLDv2Header);

    for (size_t i = 0; i < ntohs(hdr->mNumRecords) && offset < static_cast<size_t>(bufferLen); i++)
    {
        if (static_cast<size_t>(bufferLen) >= (sizeof(MLDv2Record) + offset))
        {
            MLDv2Record *record = reinterpret_cast<MLDv2Record *>(&buffer[offset]);

            otError      err;
            otIp6Address address;

            ReadIp6AddressFrom(&record->mMulticastAddress, address);

            inet_ntop(AF_INET6, &record->mMulticastAddress, addressString, sizeof(addressString));

            if (record->mRecordType == kICMPv6MLDv2RecordChangeToIncludeType)
            {
                err = otIp6SubscribeMulticastAddress(aInstance, &address);
                logAddrEvent(/* isAdd */ true, address, err);
            }
            else if (record->mRecordType == kICMPv6MLDv2RecordChangeToExcludeType)
            {
                err = otIp6UnsubscribeMulticastAddress(aInstance, &address);
                logAddrEvent(/* isAdd */ false, address, err);
            }

            offset += sizeof(MLDv2Record) + sizeof(in6_addr) * ntohs(record->mNumSources);
        }
    }

exit:
    if (ifAddrs)
    {
        freeifaddrs(ifAddrs);
    }
}
#endif

#ifdef __linux__
static void SetAddrGenModeToNone(void)
{
    struct
    {
        struct nlmsghdr  nh;
        struct ifinfomsg ifi;
        char             buf[512];
    } req;

    const uint8_t mode = IN6_ADDR_GEN_MODE_NONE;

    memset(&req, 0, sizeof(req));

    req.nh.nlmsg_len   = NLMSG_LENGTH(sizeof(struct ifinfomsg));
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
    req.nh.nlmsg_type  = RTM_NEWLINK;
    req.nh.nlmsg_pid   = 0;
    req.nh.nlmsg_seq   = ++sNetlinkSequence;

    req.ifi.ifi_index  = static_cast<int>(gNetifIndex);
    req.ifi.ifi_change = 0xffffffff;
    req.ifi.ifi_flags  = IFF_MULTICAST | IFF_NOARP;

    {
        struct rtattr *afSpec  = AddRtAttr(&req.nh, sizeof(req), IFLA_AF_SPEC, 0, 0);
        struct rtattr *afInet6 = AddRtAttr(&req.nh, sizeof(req), AF_INET6, 0, 0);
        struct rtattr *inet6AddrGenMode =
            AddRtAttr(&req.nh, sizeof(req), IFLA_INET6_ADDR_GEN_MODE, &mode, sizeof(mode));

        afInet6->rta_len += inet6AddrGenMode->rta_len;
        afSpec->rta_len += afInet6->rta_len;
    }

    if (SendNetlinkMessage(&req, req.nh.nlmsg_len) == OT_ERROR_NONE)
    {
        LogInfo("Sent request#%u to set addr_gen_mode to %d", sNetlinkSequence, mode);
    }
    else
    {
        LogWarn("Failed to send request#%u to set addr_gen_mode to %d", sNetlinkSequence, mode);
    }
}

// set up the tun device
static void platformConfigureTunDevice(otPlatformConfig *aPlatformConfig)
{
    struct ifreq ifr;
    const char  *interfaceName;

    sTunFd = open(aPlatformConfig->mTunDevice, O_RDWR | O_CLOEXEC | O_NONBLOCK);
    VerifyOrDie(sTunFd >= 0, OT_EXIT_ERROR_ERRNO);

    memset(&ifr, 0, sizeof(ifr));
    ifr.ifr_flags = IFF_TUN | IFF_NO_PI;
    if (!aPlatformConfig->mPersistentInterface)
    {
        ifr.ifr_flags |= static_cast<short>(IFF_TUN_EXCL);
    }

    interfaceName = aPlatformConfig->mInterfaceName;
    if (interfaceName)
    {
        VerifyOrDie(strlen(interfaceName) < IFNAMSIZ, OT_EXIT_INVALID_ARGUMENTS);

        strncpy(ifr.ifr_name, interfaceName, IFNAMSIZ);
    }
    else
    {
        strncpy(ifr.ifr_name, "wpan%d", IFNAMSIZ);
    }

    VerifyOrDie(ioctl(sTunFd, TUNSETIFF, static_cast<void *>(&ifr)) == 0, OT_EXIT_ERROR_ERRNO);

    strncpy(gNetifName, ifr.ifr_name, sizeof(gNetifName));

    if (aPlatformConfig->mPersistentInterface)
    {
        VerifyOrDie(ioctl(sTunFd, TUNSETPERSIST, 1) == 0, OT_EXIT_ERROR_ERRNO);
        // Set link down to reset the tun configuration.
        // This will drop all existing IP addresses on the interface.
        SetLinkState(gInstance, false);
    }

    VerifyOrDie(ioctl(sTunFd, TUNSETLINK, ARPHRD_NONE) == 0, OT_EXIT_ERROR_ERRNO);
}
#endif

#if defined(__APPLE__) && (OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_UTUN)
static void platformConfigureTunDevice(otPlatformConfig *aPlatformConfig)
{
    constexpr char      kUtunPrefix[] = "utun";
    int                 err           = 0;
    struct sockaddr_ctl addr;
    struct ctl_info     info;
    uint32_t            unit = 0; // 0: the kernel picks the lowest free utun
    const char         *name = aPlatformConfig->mInterfaceName;

    // A requested name utunN asks for that unit, which gives the interface a stable name across restarts; the
    // digits must be the whole rest of the name, written as the kernel names the interface (no leading zero).
    // The default name, which main.c passes when -I is not given, leaves the choice to the kernel, the only way
    // to a free utun; any other name cannot be honoured on macOS and is refused.
    if ((name != nullptr) && (strncmp(name, kUtunPrefix, sizeof(kUtunPrefix) - 1) == 0))
    {
        const char   *digits = name + sizeof(kUtunPrefix) - 1;
        char         *end;
        unsigned long number;

        errno  = 0;
        number = strtoul(digits, &end, 10);

        if ((*digits < '0') || (*digits > '9') || ((*digits == '0') && (digits[1] != '\0')) || (*end != '\0') ||
            (errno != 0) || (number >= UINT32_MAX) || (strlen(name) >= IFNAMSIZ))
        {
            LogCrit("Invalid utun interface name: %s", name);
            DieNow(OT_EXIT_INVALID_ARGUMENTS);
        }

        unit = static_cast<uint32_t>(number) + 1; // sc_unit is the utun number plus one
    }
    else if ((name != nullptr) && (name[0] != '\0') &&
             (strcmp(name, OPENTHREAD_POSIX_CONFIG_THREAD_NETIF_DEFAULT_NAME) != 0))
    {
        LogCrit("Interface name %s cannot be chosen on macOS: use utunN for a given utun, or none", name);
        DieNow(OT_EXIT_INVALID_ARGUMENTS);
    }

    sTunFd = ot::Posix::SocketWithCloseExec(PF_SYSTEM, SOCK_DGRAM, SYSPROTO_CONTROL, ot::Posix::kSocketNonBlock);
    VerifyOrDie(sTunFd >= 0, OT_EXIT_ERROR_ERRNO);

    memset(&info, 0, sizeof(info));
    strncpy(info.ctl_name, UTUN_CONTROL_NAME, strlen(UTUN_CONTROL_NAME));
    err = ioctl(sTunFd, CTLIOCGINFO, &info);
    VerifyOrDie(err == 0, OT_EXIT_ERROR_ERRNO);

    addr.sc_id      = info.ctl_id;
    addr.sc_len     = sizeof(addr);
    addr.sc_family  = AF_SYSTEM;
    addr.ss_sysaddr = AF_SYS_CONTROL;

    addr.sc_unit = unit;
    err          = connect(sTunFd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr));
    if (err != 0)
    {
        int error = errno; // the log call may change it, and the exit code reports it

        // EBUSY: the requested utun exists already.
        LogCrit("Failed to create %s: %s", (unit != 0) ? name : "a utun", strerror(error));
        errno = error;
        DieNow(OT_EXIT_ERROR_ERRNO);
    }

    socklen_t devNameLen;
    devNameLen = (socklen_t)sizeof(gNetifName);
    err        = getsockopt(sTunFd, SYSPROTO_CONTROL, UTUN_OPT_IFNAME, gNetifName, &devNameLen);
    VerifyOrDie(err == 0, OT_EXIT_ERROR_ERRNO);

    LogInfo("Tunnel device name = '%s'", gNetifName);
}
#endif

#if defined(__NetBSD__) || defined(__FreeBSD__)
static otError destroyTunnel(void)
{
    otError      error;
    struct ifreq ifr;

    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, gNetifName, sizeof(ifr.ifr_name));
    VerifyOrExit(ioctl(sIpFd, SIOCIFDESTROY, &ifr) == 0, perror("ioctl"); error = OT_ERROR_FAILED);
    error = OT_ERROR_NONE;

exit:
    return error;
}
#endif

#if defined(__NetBSD__) ||                                                                             \
    (defined(__APPLE__) && (OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_TUN)) || \
    defined(__FreeBSD__)
static void platformConfigureTunDevice(otPlatformConfig *aPlatformConfig)
{
    int         flags = IFF_BROADCAST | IFF_MULTICAST;
    int         err;
    const char *last_slash;
    const char *path;

    path = aPlatformConfig->mTunDevice;

    sTunFd = open(path, O_RDWR | O_NONBLOCK);
    VerifyOrDie(sTunFd >= 0, OT_EXIT_ERROR_ERRNO);

#if defined(__NetBSD__) || defined(__FreeBSD__)
    err = ioctl(sTunFd, TUNSIFMODE, &flags);
    VerifyOrDie(err == 0, OT_EXIT_ERROR_ERRNO);
#endif

    flags = 1;
    err   = ioctl(sTunFd, TUNSIFHEAD, &flags);
    VerifyOrDie(err == 0, OT_EXIT_ERROR_ERRNO);

    last_slash = strrchr(path, '/');
    VerifyOrDie(last_slash != nullptr, OT_EXIT_ERROR_ERRNO);
    last_slash++;

    strncpy(gNetifName, last_slash, sizeof(gNetifName));
}
#endif

static void platformConfigureNetLink(void)
{
#ifdef __linux__
    sNetlinkFd = ot::Posix::SocketWithCloseExec(AF_NETLINK, SOCK_DGRAM, NETLINK_ROUTE, ot::Posix::kSocketNonBlock);
#elif defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
    sNetlinkFd = ot::Posix::SocketWithCloseExec(PF_ROUTE, SOCK_RAW, 0, ot::Posix::kSocketNonBlock);
#else
#error "!! Unknown platform !!"
#endif
    VerifyOrDie(sNetlinkFd >= 0, OT_EXIT_ERROR_ERRNO);

#if defined(SOL_NETLINK)
    {
        int enable = 1;

#if defined(NETLINK_EXT_ACK)
        if (setsockopt(sNetlinkFd, SOL_NETLINK, NETLINK_EXT_ACK, &enable, sizeof(enable)) != 0)
        {
            LogWarn("Failed to enable NETLINK_EXT_ACK: %s", strerror(errno));
        }
#endif
#if defined(NETLINK_CAP_ACK)
        if (setsockopt(sNetlinkFd, SOL_NETLINK, NETLINK_CAP_ACK, &enable, sizeof(enable)) != 0)
        {
            LogWarn("Failed to enable NETLINK_CAP_ACK: %s", strerror(errno));
        }
#endif
    }
#endif

#ifdef __linux__
    {
        struct sockaddr_nl sa;

        memset(&sa, 0, sizeof(sa));
        sa.nl_family = AF_NETLINK;
        sa.nl_groups = RTMGRP_LINK | RTMGRP_IPV6_IFADDR;
        VerifyOrDie(bind(sNetlinkFd, reinterpret_cast<struct sockaddr *>(&sa), sizeof(sa)) == 0, OT_EXIT_ERROR_ERRNO);
    }
#endif

#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
    // Where the platform can filter, avoid waking up for every routing table event on the host.
#if defined(ROUTE_FILTER)
    {
        unsigned int filter = ROUTE_FILTER(RTM_IFINFO) | ROUTE_FILTER(RTM_NEWADDR) | ROUTE_FILTER(RTM_DELADDR) |
                              ROUTE_FILTER(RTM_NEWMADDR) | ROUTE_FILTER(RTM_DELMADDR);

        VerifyOrDie(setsockopt(sNetlinkFd, AF_ROUTE, ROUTE_MSGFILTER, &filter, sizeof(filter)) == 0,
                    OT_EXIT_ERROR_ERRNO);
    }
#elif defined(RO_MSGFILTER)
    {
        uint8_t filter[] = {RTM_IFINFO, RTM_NEWADDR, RTM_DELADDR};

        VerifyOrDie(setsockopt(sNetlinkFd, AF_ROUTE, RO_MSGFILTER, filter, sizeof(filter)) == 0, OT_EXIT_ERROR_ERRNO);
    }
#endif
#endif // defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
}

void platformNetifInit(otPlatformConfig *aPlatformConfig)
{
    struct ifreq ifr;

    // To silence "unused function" warning.
    (void)LogCrit;
    (void)LogWarn;
    (void)LogInfo;
    (void)LogNote;
    (void)LogDebg;

#if defined(__linux__) || defined(__NetBSD__) ||                                                       \
    (defined(__APPLE__) && (OPENTHREAD_POSIX_CONFIG_MACOS_TUN_OPTION == OT_POSIX_CONFIG_MACOS_TUN)) || \
    defined(__FreeBSD__)
    if (aPlatformConfig->mTunDevice == nullptr)
    {
        aPlatformConfig->mTunDevice = OPENTHREAD_POSIX_TUN_DEVICE;
    }
#endif

    sIpFd = ot::Posix::SocketWithCloseExec(AF_INET6, SOCK_DGRAM, IPPROTO_IP, ot::Posix::kSocketNonBlock);
    VerifyOrDie(sIpFd >= 0, OT_EXIT_ERROR_ERRNO);

    platformConfigureTunDevice(aPlatformConfig);

    // The interface carries IPv6 datagrams of at most OPENTHREAD_CONFIG_IP6_MAX_DATAGRAM_LENGTH bytes
    // on every platform; a larger packet from the host would be cut by the tunnel read.
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, gNetifName, sizeof(ifr.ifr_name));
    ifr.ifr_mtu = static_cast<int>(kMaxIp6Size);
    VerifyOrDie(ioctl(sIpFd, SIOCSIFMTU, &ifr) == 0, OT_EXIT_ERROR_ERRNO);

#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
    // A macOS utun is created up (a BSD tun is not). Start down, as a Linux tun does: OpenThread
    // brings the interface up with its IPv6, and the host's changes of the link state are passed
    // to OpenThread from there on.
    SetLinkState(gInstance, false);
#endif

    // The routing socket (netlink on Linux) is opened once the interface is in place, so that neither
    // its creation nor the change just made is queued as a link message.
    platformConfigureNetLink();

    gNetifIndex = if_nametoindex(gNetifName);
    VerifyOrDie(gNetifIndex > 0, OT_EXIT_FAILURE);

#if defined(__APPLE__) || defined(__FreeBSD__)
    // A new tun interface has no IPv6 attached yet (see `sIsIp6Attached`).
    sIsIp6Attached = false;
#endif

#if OPENTHREAD_POSIX_USE_MLD_MONITOR
    mldListenerInit();
#endif

#ifdef __linux__
    SetAddrGenModeToNone();
#endif
}

#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
void nat64Init(void)
{
    otIp4Cidr cidr;
    otError   error = OT_ERROR_NONE;

    if (otIp4CidrFromString(OPENTHREAD_POSIX_CONFIG_NAT64_CIDR, &cidr) == OT_ERROR_NONE && cidr.mLength != 0)
    {
        if ((error = otNat64SetIp4Cidr(gInstance, &cidr)) != OT_ERROR_NONE)
        {
            LogWarn("failed to set CIDR for NAT64: %s", otThreadErrorToString(error));
        }
    }
    else
    {
        LogInfo("No default NAT64 CIDR provided.");
    }
}
#endif

void platformNetifSetUp(void)
{
    assert(gInstance != nullptr);

    otIp6SetReceiveFilterEnabled(gInstance, true);
#if OPENTHREAD_CONFIG_REFERENCE_DEVICE_ENABLE
    otIcmp6SetEchoMode(gInstance, OT_ICMP6_ECHO_HANDLER_ALL);
#else
    otIcmp6SetEchoMode(gInstance, OT_ICMP6_ECHO_HANDLER_DISABLED);
#endif
    otIp6SetReceiveCallback(gInstance, processReceive, gInstance);
#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
    // We can use the same function for IPv6 and translated IPv4 messages.
    otNat64SetReceiveIp4Callback(gInstance, processReceive, gInstance);
#endif
    otIp6SetAddressCallback(gInstance, processAddressChange, gInstance);
#if OPENTHREAD_POSIX_MULTICAST_PROMISCUOUS_REQUIRED
    otIp6SetMulticastPromiscuousEnabled(aInstance, true);
#endif
#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
    nat64Init();
#endif
}

void platformNetifTearDown(void)
{
#ifdef __linux__
    DeleteAddressLabels();
#endif
#if OPENTHREAD_CONFIG_NAT64_TRANSLATOR_ENABLE
    nat64Deinit();
#endif
}

void platformNetifDeinit(void)
{
#ifdef __linux__
    FlushPendingRemoveAddresses();
#endif

    if (sTunFd != -1)
    {
        close(sTunFd);
        sTunFd = -1;

#if defined(__NetBSD__) || defined(__FreeBSD__)
        destroyTunnel();
#endif
    }

    if (sIpFd != -1)
    {
        close(sIpFd);
        sIpFd = -1;
    }

    if (sNetlinkFd != -1)
    {
        close(sNetlinkFd);
        sNetlinkFd = -1;
    }

#ifdef __linux__
    sPendingNetlinkTxQueue.Clear();
    ClearPendingNetlinkRequests();
    sPendingRemoveAddrsCount = 0;
#endif

#if OPENTHREAD_POSIX_USE_MLD_MONITOR
    if (sMLDMonitorFd != -1)
    {
        close(sMLDMonitorFd);
        sMLDMonitorFd = -1;
    }
#endif

#if defined(__APPLE__) || defined(__FreeBSD__)
    sIsIp6Attached = false;
#endif

#if defined(RTM_NEWLINK) && defined(RTM_DELLINK)
    sIsSyncingState = false;
#endif
#if defined(__APPLE__) || defined(__NetBSD__) || defined(__FreeBSD__)
    sIsHostNetifUp     = false;
    sIsSyncingFromHost = false;
#endif

    gNetifIndex = 0;
}

void platformNetifUpdateFdSet(ot::Posix::Mainloop::Context *aContext)
{
    VerifyOrExit(gNetifIndex > 0);

#ifdef __linux__
    FlushPendingRemoveAddresses();
#endif

    assert(aContext != nullptr);
    assert(sTunFd >= 0);
    assert(sNetlinkFd >= 0);
    assert(sIpFd >= 0);

    ot::Posix::Mainloop::AddToReadFdSet(sTunFd, *aContext);
    ot::Posix::Mainloop::AddToErrorFdSet(sTunFd, *aContext);
    ot::Posix::Mainloop::AddToReadFdSet(sNetlinkFd, *aContext);
    ot::Posix::Mainloop::AddToErrorFdSet(sNetlinkFd, *aContext);
#ifdef __linux__
    if (!sPendingNetlinkTxQueue.IsEmpty())
    {
        ot::Posix::Mainloop::AddToWriteFdSet(sNetlinkFd, *aContext);
    }
#endif
#if OPENTHREAD_POSIX_USE_MLD_MONITOR
    ot::Posix::Mainloop::AddToReadFdSet(sMLDMonitorFd, *aContext);
    ot::Posix::Mainloop::AddToErrorFdSet(sMLDMonitorFd, *aContext);
#endif

exit:
    return;
}

void platformNetifProcess(const ot::Posix::Mainloop::Context *aContext)
{
    assert(aContext != nullptr);
    VerifyOrExit(gNetifIndex > 0);

    if (ot::Posix::Mainloop::HasFdErrored(sTunFd, *aContext))
    {
        close(sTunFd);
        DieNow(OT_EXIT_FAILURE);
    }

    if (ot::Posix::Mainloop::HasFdErrored(sNetlinkFd, *aContext))
    {
        close(sNetlinkFd);
        DieNow(OT_EXIT_FAILURE);
    }

#if OPENTHREAD_POSIX_USE_MLD_MONITOR
    if (ot::Posix::Mainloop::HasFdErrored(sMLDMonitorFd, *aContext))
    {
        close(sMLDMonitorFd);
        DieNow(OT_EXIT_FAILURE);
    }
#endif

    if (ot::Posix::Mainloop::IsFdReadable(sTunFd, *aContext))
    {
        processTransmit(gInstance);
    }

    if (ot::Posix::Mainloop::IsFdReadable(sNetlinkFd, *aContext))
    {
        processNetlinkEvent(gInstance);
    }

#ifdef __linux__
    if (ot::Posix::Mainloop::IsFdWritable(sNetlinkFd, *aContext))
    {
        // Flush after `ProcessPendingNetlinkTx()` so any queue space it just freed up is used
        // immediately, rather than flushing first and failing on a queue that's still full from
        // before `select()` was called. Both calls are gated on the fd actually being writable so
        // a wakeup for an unrelated fd doesn't uselessly retry (and fail) against a socket that
        // select() already told us isn't ready.
        ProcessPendingNetlinkTx();
        FlushPendingRemoveAddresses();
    }
#endif

#if OPENTHREAD_POSIX_USE_MLD_MONITOR
    if (ot::Posix::Mainloop::IsFdReadable(sMLDMonitorFd, *aContext))
    {
        processMLDEvent(gInstance);
    }
#endif

exit:
    return;
}

#endif // OPENTHREAD_CONFIG_PLATFORM_NETIF_ENABLE
