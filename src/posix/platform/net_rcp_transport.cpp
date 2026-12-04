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

/**
 * @file
 *   This file implements the helpers shared by the network RCP transports.
 */

#include "openthread-posix-config.h"

#include "net_rcp_transport.hpp"

#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE || OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

namespace ot {
namespace Posix {
namespace NetRcp {

uint64_t MonotonicNowUs(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);

    return static_cast<uint64_t>(now.tv_sec) * 1000000u + static_cast<uint64_t>(now.tv_nsec) / 1000u;
}

bool SocketAddress::Equals(const SocketAddress &aOther) const
{
    bool same = false;

    if (mAddress.ss_family != aOther.mAddress.ss_family)
    {
        same = false;
    }
    else if (mAddress.ss_family == AF_INET)
    {
        const sockaddr_in *a = reinterpret_cast<const sockaddr_in *>(&mAddress);
        const sockaddr_in *b = reinterpret_cast<const sockaddr_in *>(&aOther.mAddress);

        same = (a->sin_addr.s_addr == b->sin_addr.s_addr) && (a->sin_port == b->sin_port);
    }
    else if (mAddress.ss_family == AF_INET6)
    {
        const sockaddr_in6 *a = reinterpret_cast<const sockaddr_in6 *>(&mAddress);
        const sockaddr_in6 *b = reinterpret_cast<const sockaddr_in6 *>(&aOther.mAddress);

        same = (memcmp(&a->sin6_addr, &b->sin6_addr, sizeof(a->sin6_addr)) == 0) && (a->sin6_port == b->sin6_port);
    }

    return same;
}

const char *SocketAddress::ToString(char *aBuffer, size_t aSize) const
{
    char host[INET6_ADDRSTRLEN] = "?";

    if (mAddress.ss_family == AF_INET)
    {
        const sockaddr_in *a = reinterpret_cast<const sockaddr_in *>(&mAddress);

        inet_ntop(AF_INET, &a->sin_addr, host, sizeof(host));
        snprintf(aBuffer, aSize, "%s:%u", host, ntohs(a->sin_port));
    }
    else if (mAddress.ss_family == AF_INET6)
    {
        const sockaddr_in6 *a = reinterpret_cast<const sockaddr_in6 *>(&mAddress);

        inet_ntop(AF_INET6, &a->sin6_addr, host, sizeof(host));
        snprintf(aBuffer, aSize, "[%s]:%u", host, ntohs(a->sin6_port));
    }
    else
    {
        snprintf(aBuffer, aSize, "?");
    }

    return aBuffer;
}

} // namespace NetRcp
} // namespace Posix
} // namespace ot

#endif // OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE || OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
