/*
 *  Copyright (c) 2023, The OpenThread Authors.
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

#include "resolver.hpp"
#include "ip6_utils.hpp"

#include "platform-posix.h"

#include <openthread/border_routing.h>
#include <openthread/logging.h>
#include <openthread/message.h>
#include <openthread/nat64.h>
#include <openthread/openthread-system.h>
#include <openthread/udp.h>
#include <openthread/platform/dns.h>
#include <openthread/platform/time.h>

#include "common/code_utils.hpp"
#include "common/debug.hpp"
#include "common/encoding.hpp"

#include <arpa/inet.h>
#include <arpa/nameser.h>
#include <cassert>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <string>

#if OPENTHREAD_CONFIG_DNS_UPSTREAM_QUERY_ENABLE

using namespace ot::Posix::Ip6Utils;

namespace {
constexpr char kResolvConfFullPath[] = "/etc/resolv.conf";
constexpr char kNameserverItem[]     = "nameserver";

constexpr uint16_t kDnsServerPort   = 53;
constexpr uint16_t kDnsHeaderSize   = 12;
constexpr uint8_t  kDnsFlagsOffset  = 2;
constexpr uint8_t  kDnsResponseFlag = 0x80;
} // namespace

ot::Posix::Resolver gResolver;

namespace ot {
namespace Posix {

void Resolver::Init(void)
{
    memset(mUpstreamTransaction, 0, sizeof(mUpstreamTransaction));
    LoadDnsServerListFromConf();
}

void Resolver::Setup(void)
{
    OT_ASSERT(gInstance != nullptr);

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
    otBorderRoutingSetRdnssAddrCallback(gInstance, &Resolver::BorderRoutingRdnssCallback, this);
#endif
}

void Resolver::TryRefreshDnsServerList(void)
{
    uint64_t now = otPlatTimeGet();

    if (now > mUpstreamDnsServerListFreshness + kDnsServerListCacheTimeoutMs ||
        (mUpstreamDnsServerCount == 0 && now > mUpstreamDnsServerListFreshness + kDnsServerListNullCacheTimeoutMs))
    {
        LoadDnsServerListFromConf();
    }
}

bool Resolver::IsUpstreamQueryAvailable(void)
{
    TryRefreshDnsServerList();

    return mUpstreamDnsServerCount + mRecursiveDnsServerCount > 0;
}

void Resolver::LoadDnsServerListFromConf(void)
{
    std::string   line;
    std::ifstream fp;
    otIp4Address  ip4Address;
    otIp6Address  ip6Address;

    VerifyOrExit(mIsResolvConfEnabled);

    mUpstreamDnsServerCount = 0;

    fp.open(kResolvConfFullPath);

    while (fp.good() && std::getline(fp, line) && mUpstreamDnsServerCount < kMaxUpstreamServerCount)
    {
        const char *addressString = &line.c_str()[sizeof(kNameserverItem)];

        // Skip the lines that don't start with "nameserver"
        if (line.find(kNameserverItem, 0))
        {
            continue;
        }

        if (inet_pton(AF_INET, addressString, &ip4Address) == 1)
        {
            otIp4ToIp4MappedIp6Address(&ip4Address, &ip6Address);
        }
        else if (inet_pton(AF_INET6, addressString, &ip6Address) != 1)
        {
            continue;
        }

        LogInfo("Got nameserver #%u: %s", mUpstreamDnsServerCount, addressString);
        mUpstreamDnsServerList[mUpstreamDnsServerCount] = ip6Address;
        mUpstreamDnsServerCount++;
    }

    if (mUpstreamDnsServerCount == 0)
    {
        LogCrit("No domain name servers found in %s", kResolvConfFullPath);
    }

    mUpstreamDnsServerListFreshness = otPlatTimeGet();
exit:
    return;
}

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
void Resolver::BorderRoutingRdnssCallback(void *aResolver)
{
    static_cast<Resolver *>(aResolver)->BorderRoutingRdnssCallback();
}

void Resolver::BorderRoutingRdnssCallback(void)
{
    otBorderRoutingPrefixTableIterator iterator;
    otBorderRoutingRdnssAddrEntry      entry;
    otBorderRoutingRdnssAddrEntry      rdnssEntries[kMaxRecursiveServerCount + 1];
    otIp6Address                       rdnssServers[kMaxRecursiveServerCount];
    uint32_t                           numEntries = 0;

    otBorderRoutingPrefixTableInitIterator(gInstance, &iterator);

    while (otBorderRoutingGetNextRdnssAddrEntry(gInstance, &iterator, &entry) == OT_ERROR_NONE)
    {
        uint32_t i = 0;

        // Check if the entry address is already in the list.
        for (; i < numEntries; ++i)
        {
            if (otIp6IsAddressEqual(&entry.mAddress, &rdnssEntries[i].mAddress))
            {
                rdnssEntries[i].mLifetime = OT_MAX(rdnssEntries[i].mLifetime, entry.mLifetime);

                break;
            }
        }

        // If the address is not a duplicate, add the entry to the entry list.
        if (i == numEntries)
        {
            rdnssEntries[numEntries++] = entry;

            std::sort(rdnssEntries, rdnssEntries + numEntries,
                      [](const otBorderRoutingRdnssAddrEntry &a, const otBorderRoutingRdnssAddrEntry &b) {
                          bool result = false;

                          if (a.mLifetime != b.mLifetime)
                          {
                              result = a.mLifetime > b.mLifetime;
                          }
                          else
                          {
                              // If lifetimes are equal, prefer the one with the larger numeric values
                              for (uint8_t j = 0; j < sizeof(otIp6Address); j++)
                              {
                                  if (a.mAddress.mFields.m8[j] != b.mAddress.mFields.m8[j])
                                  {
                                      result = a.mAddress.mFields.m8[j] > b.mAddress.mFields.m8[j];
                                      break;
                                  }
                              }
                          }

                          return result;
                      });

            numEntries = OT_MIN(numEntries, kMaxRecursiveServerCount);
        }
    }

    for (uint32_t i = 0; i < numEntries; i++)
    {
        rdnssServers[i] = rdnssEntries[i].mAddress;
    }

    SetRecursiveDnsServerList(rdnssServers, numEntries);
}
#endif // OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE

otError Resolver::SendQueryToServer(Transaction        *aTxn,
                                    const otIp6Address &aServerAddress,
                                    const char         *aPacket,
                                    uint16_t            aLength,
                                    bool                aViaInfraNetif)
{
    otError      error = OT_ERROR_NONE;
    otIp4Address ip4Addr;
    sockaddr_in  serverAddr4 = {};
    sockaddr_in6 serverAddr6 = {};

    if (otIp4FromIp4MappedIp6Address(&aServerAddress, &ip4Addr) == OT_ERROR_NONE)
    {
        memcpy(&serverAddr4.sin_addr.s_addr, &ip4Addr, sizeof(otIp4Address));
        serverAddr4.sin_family = AF_INET;
        serverAddr4.sin_port   = htons(kDnsServerPort);

        VerifyOrExit(sendto(aTxn->mUdpFd4, aPacket, aLength, MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&serverAddr4),
                            sizeof(serverAddr4)) > 0,
                     error = OT_ERROR_NO_ROUTE);
    }
    else
    {
        int fd = (aViaInfraNetif && aTxn->mInfraUdpFd6 >= 0) ? aTxn->mInfraUdpFd6 : aTxn->mUdpFd6;

        memcpy(&serverAddr6.sin6_addr, &aServerAddress, sizeof(otIp6Address));
        serverAddr6.sin6_family = AF_INET6;
        serverAddr6.sin6_port   = htons(kDnsServerPort);
        if (IsIp6AddressLinkLocal(aServerAddress))
        {
            // Network interface index is required for link local destinations
            serverAddr6.sin6_scope_id = aTxn->mQueryInfo.mInfraNetifIndex;
        }

        VerifyOrExit(sendto(fd, aPacket, aLength, MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&serverAddr6),
                            sizeof(serverAddr6)) > 0,
                     error = OT_ERROR_NO_ROUTE);
    }

    if (aTxn->mQueryInfo.mServerCount < OT_ARRAY_LENGTH(aTxn->mQueryInfo.mServers))
    {
        aTxn->mQueryInfo.mServers[aTxn->mQueryInfo.mServerCount++] = aServerAddress;
    }

    LogInfo("Forwarded DNS query %p to %s", static_cast<void *>(aTxn), Ip6AddressString(&aServerAddress).AsCString());

exit:
    return error;
}

void Resolver::Query(otPlatDnsUpstreamQuery *aTxn, const otMessage *aQuery)
{
    char         packet[kMaxDnsMessageSize];
    otError      error       = OT_ERROR_NONE;
    uint16_t     length      = otMessageGetLength(aQuery);
    uint32_t     serverCount = 0;
    Transaction *txn         = nullptr;

    VerifyOrExit(length >= kDnsHeaderSize, error = OT_ERROR_INVALID_ARGS);
    VerifyOrExit(length <= kMaxDnsMessageSize, error = OT_ERROR_NO_BUFS);
    VerifyOrExit(otMessageRead(aQuery, 0, &packet, sizeof(packet)) == length, error = OT_ERROR_NO_BUFS);

    txn = AllocateTransaction(aTxn);
    VerifyOrExit(txn != nullptr, error = OT_ERROR_NO_BUFS);
    TryRefreshDnsServerList();

    txn->mQueryInfo.mInfraNetifIndex = otSysGetInfraNetifIndex();
    txn->mQueryInfo.mMessageId       = BigEndian::ReadUint16(reinterpret_cast<const uint8_t *>(packet));
    txn->mQueryInfo.mServerCount     = 0;

    for (uint32_t i = 0; i < mRecursiveDnsServerCount; i++)
    {
        if (SendQueryToServer(txn, mRecursiveDnsServerList[i], packet, length, /* aViaInfraNetif */ true) ==
            OT_ERROR_NONE)
        {
            serverCount++;
        }
    }

    for (uint32_t i = 0; i < mUpstreamDnsServerCount; i++)
    {
        if (SendQueryToServer(txn, mUpstreamDnsServerList[i], packet, length, /* aViaInfraNetif */ false) ==
            OT_ERROR_NONE)
        {
            serverCount++;
        }
    }

    VerifyOrExit(serverCount > 0, error = OT_ERROR_NO_ROUTE);

    LogInfo("Forwarded DNS query %p to %u server(s).", static_cast<void *>(aTxn), serverCount);

exit:
    if (error != OT_ERROR_NONE)
    {
        LogWarn("Failed to forward DNS query %p to server: %s", static_cast<void *>(aTxn),
                otThreadErrorToString(error));
        if (txn != nullptr)
        {
            CloseTransaction(txn);
        }
    }
}

void Resolver::Cancel(otPlatDnsUpstreamQuery *aTxn)
{
    Transaction *txn = GetTransaction(aTxn);

    if (txn != nullptr)
    {
        CloseTransaction(txn);
    }

    otPlatDnsUpstreamQueryDone(gInstance, aTxn, nullptr);
}

Resolver::Transaction *Resolver::AllocateTransaction(otPlatDnsUpstreamQuery *aThreadTxn)
{
    int          fd4OrError = 0;
    int          fd6OrError = 0;
    Transaction *ret        = nullptr;

    for (Transaction &txn : mUpstreamTransaction)
    {
        if (txn.mThreadTxn == nullptr)
        {
            fd4OrError = CreateUdpSocket(AF_INET, /* aBindToInfraNetif */ false);
            if (fd4OrError < 0)
            {
                LogInfo("Failed to create socket for upstream resolver: %d", fd4OrError);
                break;
            }

            fd6OrError = CreateUdpSocket(AF_INET6, /* aBindToInfraNetif */ false);
            if (fd6OrError < 0)
            {
                LogInfo("Failed to create socket for upstream resolver: %d", fd6OrError);
                close(fd4OrError);
                break;
            }

            ret               = &txn;
            ret->mUdpFd4      = fd4OrError;
            ret->mUdpFd6      = fd6OrError;
            ret->mInfraUdpFd6 = -1;
#if OPENTHREAD_POSIX_CONFIG_UPSTREAM_DNS_BIND_TO_INFRA_NETIF
            if (mRecursiveDnsServerCount > 0)
            {
                ret->mInfraUdpFd6 = CreateUdpSocket(AF_INET6, /* aBindToInfraNetif */ true);
                if (ret->mInfraUdpFd6 < 0)
                {
                    LogInfo("Failed to create infra-bound socket for upstream resolver, using unbound socket");
                }
            }
#endif
            ret->mThreadTxn = aThreadTxn;
            break;
        }
    }

    return ret;
}

Resolver::ResponseAction Resolver::CheckResponse(const QueryInfo        &aQueryInfo,
                                                 const sockaddr_storage &aSender,
                                                 const uint8_t          *aResponse,
                                                 uint16_t                aLength)
{
    ResponseAction action       = kIgnoreResponse;
    bool           isFromServer = false;
    otIp6Address   address      = {};
    uint16_t       port         = 0;

    switch (aSender.ss_family)
    {
    case AF_INET:
    {
        const sockaddr_in *sender4 = reinterpret_cast<const sockaddr_in *>(&aSender);
        otIp4Address       ip4Address;

        memcpy(&ip4Address, &sender4->sin_addr.s_addr, sizeof(ip4Address));
        otIp4ToIp4MappedIp6Address(&ip4Address, &address);
        port = ntohs(sender4->sin_port);
        break;
    }

    case AF_INET6:
    {
        const sockaddr_in6 *sender6 = reinterpret_cast<const sockaddr_in6 *>(&aSender);
        otIp4Address        ip4Address;

        ReadIp6AddressFrom(&sender6->sin6_addr, address);

        // IPv4 servers are only queried over the IPv4 socket.
        VerifyOrExit(otIp4FromIp4MappedIp6Address(&address, &ip4Address) != OT_ERROR_NONE);

        // Link-local servers are only queried on the infra interface.
        VerifyOrExit(!IsIp6AddressLinkLocal(address) || (sender6->sin6_scope_id == aQueryInfo.mInfraNetifIndex));

        port = ntohs(sender6->sin6_port);
        break;
    }

    default:
        ExitNow();
    }

    VerifyOrExit(port == kDnsServerPort);

    for (uint8_t i = 0; i < aQueryInfo.mServerCount; i++)
    {
        if (otIp6IsAddressEqual(&address, &aQueryInfo.mServers[i]))
        {
            isFromServer = true;
            break;
        }
    }

    VerifyOrExit(isFromServer);

    // The datagram has the address of a server the query was sent to. If it does not answer the query, the
    // transaction ends without a response, so that a sender forging that address gets a single attempt at the
    // message ID rather than one with every datagram.
    action = kRejectResponse;

    VerifyOrExit(aLength >= kDnsHeaderSize);
    VerifyOrExit((aResponse[kDnsFlagsOffset] & kDnsResponseFlag) != 0);
    VerifyOrExit(BigEndian::ReadUint16(aResponse) == aQueryInfo.mMessageId);

    action = kForwardResponse;

exit:
    return action;
}

void Resolver::HandleResponse(Transaction &aTxn, int aFd)
{
    uint8_t          response[kMaxDnsMessageSize];
    sockaddr_storage sender;
    socklen_t        senderLength = sizeof(sender);
    ssize_t          readSize;
    otError          error   = OT_ERROR_NONE;
    otMessage       *message = nullptr;
    ResponseAction   action  = kRejectResponse;

    memset(&sender, 0, sizeof(sender));

    readSize =
        recvfrom(aFd, response, sizeof(response), MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&sender), &senderLength);

    if (readSize < 0)
    {
        if ((errno == EAGAIN) || (errno == EWOULDBLOCK) || (errno == EINTR))
        {
            action = kIgnoreResponse;
        }

        ExitNow();
    }

    action = CheckResponse(aTxn.mQueryInfo, sender, response, static_cast<uint16_t>(readSize));
    VerifyOrExit(action == kForwardResponse,
                 LogInfo("Dropped an unexpected datagram for DNS query %p", static_cast<void *>(aTxn.mThreadTxn)));

    message = otUdpNewMessage(gInstance, nullptr);
    VerifyOrExit(message != nullptr, error = OT_ERROR_NO_BUFS);
    SuccessOrExit(error = otMessageAppend(message, response, static_cast<uint16_t>(readSize)));

exit:
    if (readSize < 0)
    {
        LogInfo("Failed to read response from upstream resolver socket: %d", errno);
    }
    if (error != OT_ERROR_NONE)
    {
        LogInfo("Failed to forward upstream DNS response: %s", otThreadErrorToString(error));

        if (message != nullptr)
        {
            otMessageFree(message);
            message = nullptr;
        }
    }
    if (action != kIgnoreResponse)
    {
        otPlatDnsUpstreamQuery *threadTxn = aTxn.mThreadTxn;

        // Without a response to forward, `message` is `nullptr`, which releases the OpenThread transaction right away.
        CloseTransaction(&aTxn);
        otPlatDnsUpstreamQueryDone(gInstance, threadTxn, message);
    }
}

Resolver::Transaction *Resolver::GetTransaction(otPlatDnsUpstreamQuery *aThreadTxn)
{
    Transaction *ret = nullptr;

    for (Transaction &txn : mUpstreamTransaction)
    {
        if (txn.mThreadTxn == aThreadTxn)
        {
            ret = &txn;
            break;
        }
    }

    return ret;
}

void Resolver::CloseTransaction(Transaction *aTxn)
{
    if (aTxn->mUdpFd4 >= 0)
    {
        close(aTxn->mUdpFd4);
        aTxn->mUdpFd4 = -1;
    }
    if (aTxn->mUdpFd6 >= 0)
    {
        close(aTxn->mUdpFd6);
        aTxn->mUdpFd6 = -1;
    }
    if (aTxn->mInfraUdpFd6 >= 0)
    {
        close(aTxn->mInfraUdpFd6);
        aTxn->mInfraUdpFd6 = -1;
    }
    aTxn->mThreadTxn = nullptr;
}

void Resolver::UpdateFdSet(Mainloop::Context &aContext)
{
    for (Transaction &txn : mUpstreamTransaction)
    {
        if (txn.mThreadTxn != nullptr)
        {
            Mainloop::AddToReadFdSet(txn.mUdpFd4, aContext);
            Mainloop::AddToErrorFdSet(txn.mUdpFd4, aContext);
            Mainloop::AddToReadFdSet(txn.mUdpFd6, aContext);
            Mainloop::AddToErrorFdSet(txn.mUdpFd6, aContext);
            if (txn.mInfraUdpFd6 >= 0)
            {
                Mainloop::AddToReadFdSet(txn.mInfraUdpFd6, aContext);
                Mainloop::AddToErrorFdSet(txn.mInfraUdpFd6, aContext);
            }
        }
    }
}

void Resolver::Process(const Mainloop::Context &aContext)
{
    for (Transaction &txn : mUpstreamTransaction)
    {
        if (txn.mThreadTxn != nullptr)
        {
            // Note: On Linux, we can only get the error via read, so they should share the same logic.
            // `HandleResponse()` may close the transaction, so this is checked again before each of the other sockets.
            if (Mainloop::HasFdErrored(txn.mUdpFd4, aContext) || Mainloop::IsFdReadable(txn.mUdpFd4, aContext))
            {
                HandleResponse(txn, txn.mUdpFd4);
            }
            if ((txn.mThreadTxn != nullptr) &&
                (Mainloop::HasFdErrored(txn.mUdpFd6, aContext) || Mainloop::IsFdReadable(txn.mUdpFd6, aContext)))
            {
                HandleResponse(txn, txn.mUdpFd6);
            }
            if ((txn.mThreadTxn != nullptr) && (txn.mInfraUdpFd6 >= 0) &&
                (Mainloop::HasFdErrored(txn.mInfraUdpFd6, aContext) ||
                 Mainloop::IsFdReadable(txn.mInfraUdpFd6, aContext)))
            {
                HandleResponse(txn, txn.mInfraUdpFd6);
            }
        }
    }
}

void Resolver::SetUpstreamDnsServers(const otIp6Address *aUpstreamDnsServers, uint32_t aNumServers)
{
    mUpstreamDnsServerCount = OT_MIN(aNumServers, static_cast<uint32_t>(kMaxUpstreamServerCount));
    memcpy(mUpstreamDnsServerList, aUpstreamDnsServers, mUpstreamDnsServerCount * sizeof(otIp6Address));

    LogInfo("Set upstream DNS server list, count: %d", mUpstreamDnsServerCount);
}

void Resolver::SetRecursiveDnsServerList(const otIp6Address *aRecursiveDnsServers, uint32_t aNumServers)
{
    mRecursiveDnsServerCount = OT_MIN(aNumServers, static_cast<uint32_t>(kMaxRecursiveServerCount));
    memcpy(mRecursiveDnsServerList, aRecursiveDnsServers, mRecursiveDnsServerCount * sizeof(otIp6Address));

    LogInfo("Set recursive DNS server list, count: %d", mRecursiveDnsServerCount);
}

int Resolver::CreateUdpSocket(sa_family_t aFamily, bool aBindToInfraNetif)
{
    int fd = -1;

    fd = socket(aFamily, SOCK_DGRAM, IPPROTO_UDP);
    VerifyOrExit(fd >= 0, LogDebg("Failed to create the UDP socket: %s", strerror(errno)));

#if OPENTHREAD_POSIX_CONFIG_UPSTREAM_DNS_BIND_TO_INFRA_NETIF
    if (aBindToInfraNetif)
    {
        const char *infraNetifName = otSysGetInfraNetifName();
        int         rval;

        if (infraNetifName == nullptr || infraNetifName[0] == '\0')
        {
            LogDebg("No infra network interface available");
            close(fd);
            fd = -1;
            ExitNow();
        }

        assert(aFamily == AF_INET6);

#ifdef __linux__
        rval = setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, infraNetifName, strlen(infraNetifName));
#else
        {
            // IPV6_BOUND_IF takes the interface index, and 0 would unbind the socket; the index the stack
            // tracks is the one used for the scope of the queries as well.
            uint32_t ifIndex = otSysGetInfraNetifIndex();

            if (ifIndex == 0)
            {
                LogDebg("No index for infra interface %s", infraNetifName);
                close(fd);
                fd = -1;
                ExitNow();
            }

            rval = setsockopt(fd, IPPROTO_IPV6, IPV6_BOUND_IF, &ifIndex, sizeof(ifIndex));
        }
#endif // __linux__

        if (rval < 0)
        {
            LogDebg("Failed to bind the UDP socket to infra interface %s: %s", infraNetifName, strerror(errno));
            close(fd);
            fd = -1;
            ExitNow();
        }
    }
#else
    OT_UNUSED_VARIABLE(aBindToInfraNetif);
#endif

exit:
    return fd;
}

} // namespace Posix
} // namespace ot

void platformResolverProcess(const otSysMainloopContext *aContext) { gResolver.Process(*aContext); }

void platformResolverUpdateFdSet(otSysMainloopContext *aContext) { gResolver.UpdateFdSet(*aContext); }

void platformResolverSetUp(void) { gResolver.Setup(); }

void platformResolverInit(void) { gResolver.Init(); }

bool otPlatDnsIsUpstreamQueryAvailable(otInstance *aInstance)
{
    OT_UNUSED_VARIABLE(aInstance);

    return gResolver.IsUpstreamQueryAvailable();
}

void otPlatDnsStartUpstreamQuery(otInstance *aInstance, otPlatDnsUpstreamQuery *aTxn, const otMessage *aQuery)
{
    OT_UNUSED_VARIABLE(aInstance);

    gResolver.Query(aTxn, aQuery);
}

void otPlatDnsCancelUpstreamQuery(otInstance *aInstance, otPlatDnsUpstreamQuery *aTxn)
{
    OT_UNUSED_VARIABLE(aInstance);

    gResolver.Cancel(aTxn);
}

void otSysUpstreamDnsServerSetResolvConfEnabled(bool aEnabled) { gResolver.SetResolvConfEnabled(aEnabled); }

void otSysUpstreamDnsSetServerList(const otIp6Address *aUpstreamDnsServers, int aNumServers)
{
    gResolver.SetUpstreamDnsServers(aUpstreamDnsServers, aNumServers);
}

#endif // OPENTHREAD_CONFIG_DNS_UPSTREAM_QUERY_ENABLE
