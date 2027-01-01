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

#ifndef OT_POSIX_PLATFORM_RESOLVER_HPP_
#define OT_POSIX_PLATFORM_RESOLVER_HPP_

#include <openthread/openthread-system.h>
#include <openthread/platform/dns.h>

#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/socket.h>

#include "logger.hpp"
#include "mainloop.hpp"

#if OPENTHREAD_CONFIG_DNS_UPSTREAM_QUERY_ENABLE

namespace ot {
namespace Posix {

class Resolver : public Logger<Resolver>
{
public:
    static constexpr char kLogModuleName[] = "Resolver"; ///< Module name used for logging.

    static constexpr ssize_t kMaxDnsMessageSize           = 512;
    static constexpr ssize_t kMaxUpstreamTransactionCount = 16;
    static constexpr ssize_t kMaxUpstreamServerCount      = 3;
    static constexpr ssize_t kMaxRecursiveServerCount     = 3;

    /**
     * Represents what to do with a datagram received on a socket of an upstream query.
     */
    enum ResponseAction : uint8_t
    {
        kForwardResponse, ///< It answers the query: forward it and finish the transaction.
        kIgnoreResponse,  ///< It is not from a server the query was sent to: drop it and keep waiting.
        kRejectResponse,  ///< It is from such a server but does not answer the query: finish without forwarding it.
    };

    /**
     * Represents what is recorded about a forwarded query to check the datagrams received for it.
     */
    struct QueryInfo
    {
        uint32_t     mInfraNetifIndex;                                             ///< The infra interface index.
        uint16_t     mMessageId;                                                   ///< The DNS message ID.
        uint8_t      mServerCount;                                                 ///< The number of servers.
        otIp6Address mServers[kMaxUpstreamServerCount + kMaxRecursiveServerCount]; ///< The servers it was sent to.
    };

    /**
     * Initialize the upstream DNS resolver.
     */
    void Init(void);

    /**
     * Sets up the upstream DNS resolver.
     *
     * @note This method is called after OpenThread instance is created.
     */
    void Setup(void);

    /**
     * Indicates whether an upstream DNS server is available for queries.
     *
     * @retval TRUE   An upstream DNS server is available.
     * @retval FALSE  An upstream DNS server is not available.
     */
    bool IsUpstreamQueryAvailable(void);

    /**
     * Sends the query to the upstream.
     *
     * @param[in] aTxn   A pointer to the OpenThread upstream DNS query transaction.
     * @param[in] aQuery A pointer to a message for the payload of the DNS query.
     */
    void Query(otPlatDnsUpstreamQuery *aTxn, const otMessage *aQuery);

    /**
     * Cancels a upstream DNS query transaction.
     *
     * @param[in] aTxn   A pointer to the OpenThread upstream DNS query transaction.
     */
    void Cancel(otPlatDnsUpstreamQuery *aTxn);

    /**
     * Updates the file descriptor sets with file descriptors used by the radio driver.
     *
     * @param[in,out]  aContext  The mainloop context.
     */
    void UpdateFdSet(Mainloop::Context &aContext);

    /**
     * Handles the result of select.
     *
     * @param[in]  aContext  The mainloop context.
     */
    void Process(const Mainloop::Context &aContext);

    /**
     * Sets whether to retrieve upstream DNS servers from "resolv.conf".
     *
     * @param[in] aEnabled  TRUE if enable retrieving upstream DNS servers from "resolv.conf", FALSE otherwise.
     */
    void SetResolvConfEnabled(bool aEnabled) { mIsResolvConfEnabled = aEnabled; }

    /**
     * Sets the upstream DNS servers.
     *
     * @param[in] aUpstreamDnsServers  A pointer to the list of upstream DNS server addresses. Each address could be an
     *                                 IPv6 address or an IPv4-mapped IPv6 address.
     * @param[in] aNumServers          The number of upstream DNS servers.
     */
    void SetUpstreamDnsServers(const otIp6Address *aUpstreamDnsServers, uint32_t aNumServers);

    /**
     * Sets the list of recursive DNS servers.
     *
     * @param[in] aRecursiveDnsServers A pointer to the list of IPv6 recursive DNS server addresses.
     * @param[in] aNumServers          The number of recursive DNS servers.
     */
    void SetRecursiveDnsServerList(const otIp6Address *aRecursiveDnsServers, uint32_t aNumServers);

    /**
     * Decides what to do with a datagram received on a socket of an upstream query.
     *
     * A response is only forwarded when it comes from the DNS port of a server the query was sent to and carries the
     * message ID of the query. A link-local server also has to be on the infra interface the query was sent on.
     *
     * @param[in] aQueryInfo  The query the socket was opened for.
     * @param[in] aSender     The source address of the datagram.
     * @param[in] aResponse   A pointer to the payload of the datagram.
     * @param[in] aLength     The length of the payload in bytes.
     *
     * @returns The action to take.
     */
    static ResponseAction CheckResponse(const QueryInfo        &aQueryInfo,
                                        const sockaddr_storage &aSender,
                                        const uint8_t          *aResponse,
                                        uint16_t                aLength);

private:
    static constexpr uint64_t kDnsServerListNullCacheTimeoutMs = 1 * 60 * 1000;  // 1 minute
    static constexpr uint64_t kDnsServerListCacheTimeoutMs     = 10 * 60 * 1000; // 10 minutes

    struct Transaction
    {
        otPlatDnsUpstreamQuery *mThreadTxn;
        int                     mUdpFd4;
        int                     mUdpFd6;
        // Socket bound to the infra netif, used for recursive DNS servers discovered
        // on that link. -1 when unavailable (queries then use the unbound `mUdpFd6`).
        int       mInfraUdpFd6;
        QueryInfo mQueryInfo;
    };

    static int CreateUdpSocket(sa_family_t aFamily, bool aBindToInfraNetif);

    Transaction *GetTransaction(otPlatDnsUpstreamQuery *aThreadTxn);
    Transaction *AllocateTransaction(otPlatDnsUpstreamQuery *aThreadTxn);

    otError SendQueryToServer(Transaction        *aTxn,
                              const otIp6Address &aServerAddress,
                              const char         *aPacket,
                              uint16_t            aLength,
                              bool                aViaInfraNetif);
    void    HandleResponse(Transaction &aTxn, int aFd);
    void    CloseTransaction(Transaction *aTxn);
    void    TryRefreshDnsServerList(void);
    void    LoadDnsServerListFromConf(void);

#if OPENTHREAD_CONFIG_BORDER_ROUTING_ENABLE
    static void BorderRoutingRdnssCallback(void *aResolver);
    void        BorderRoutingRdnssCallback(void);
#endif

    bool         mIsResolvConfEnabled    = OPENTHREAD_POSIX_CONFIG_RESOLV_CONF_ENABLED_INIT;
    uint32_t     mUpstreamDnsServerCount = 0;
    otIp6Address mUpstreamDnsServerList[kMaxUpstreamServerCount];
    uint64_t     mUpstreamDnsServerListFreshness = 0;

    uint32_t     mRecursiveDnsServerCount = 0;
    otIp6Address mRecursiveDnsServerList[kMaxRecursiveServerCount];

    Transaction mUpstreamTransaction[kMaxUpstreamTransactionCount];
};

} // namespace Posix
} // namespace ot

#endif // OPENTHREAD_CONFIG_DNS_UPSTREAM_QUERY_ENABLE

#endif // OT_POSIX_PLATFORM_RESOLVER_HPP_
