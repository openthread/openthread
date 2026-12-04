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
 *   This file includes definitions for the network RCP shim transport: the retry shim over the owner's UDP socket.
 *
 *   A source address and port opens a connection with a DATA of `seq` 0 and `base` 0 (the bridge starts both windows
 *   at 0 on every connection, from a fresh port), replacing any previous connection. Any other datagram from a source
 *   that is not the connection's peer is dropped and counted, so late datagrams of an old connection never reach the
 *   RCP driver. No datagram from the peer for the idle timeout ends the connection; the bridge keeps an idle
 *   connection alive with empty DATA, which the host acknowledges.
 */

#ifndef OT_POSIX_PLATFORM_NET_RCP_SHIM_TRANSPORT_HPP_
#define OT_POSIX_PLATFORM_NET_RCP_SHIM_TRANSPORT_HPP_

#include "net_rcp_shim.hpp"
#include "net_rcp_transport.hpp"

namespace ot {
namespace Posix {
namespace NetRcp {

/**
 * The shim transport.
 */
class ShimTransport : public Transport
{
public:
    /**
     * Counters since `Init()`, including the sums over every connection's sender and receiver.
     */
    struct Counters
    {
        uint32_t mConnections;     ///< Connections opened.
        uint32_t mIdleTimeouts;    ///< Connections ended by the idle timeout.
        uint32_t mNoConnection;    ///< Datagrams from a source that is not the connection's peer.
        uint32_t mMalformed;       ///< Undecodable datagrams.
        uint32_t mTxFull;          ///< Frames the sender's window refused.
        uint32_t mRetransmissions; ///< DATA sent again.
        uint32_t mExpired;         ///< Frames given up after 2 s.
        uint32_t mDuplicates;      ///< Repeated DATA received.
        uint32_t mLost;            ///< Frames the bridge gave up on.
        uint32_t mRxOverflows;     ///< DATA neither buffered nor acknowledged.
    };

    /**
     * Initializes the transport.
     *
     * @param[in] aCallbacks  The owner.
     */
    explicit ShimTransport(Callbacks &aCallbacks);

    /**
     * Forgets any connection, clears the counters and sets the timers.
     *
     * @param[in] aRetryUs        The retry interval in microseconds.
     * @param[in] aIdleTimeoutUs  The idle timeout in microseconds.
     */
    void Init(uint64_t aRetryUs, uint64_t aIdleTimeoutUs);

    void HandleDatagram(const uint8_t *aDatagram, size_t aLength, const SocketAddress &aPeer, uint64_t aNowUs) override;
    otError  SendFrame(const uint8_t *aFrame, uint16_t aLength, uint64_t aNowUs) override;
    uint64_t Process(uint64_t aNowUs) override;
    bool     IsConnected(void) const override { return mConnected; }
    void     Disconnect(uint64_t aNowUs) override;
    void     Deinit(void) override;

    /**
     * Returns the counters.
     *
     * @returns The counters.
     */
    Counters GetCounters(void) const;

private:
    void        Close(void);
    void        RunSender(uint64_t aNowUs);
    static void HandleDelivered(void *aContext, const uint8_t *aFrame, uint16_t aLength);
    static void HandleSend(void *aContext, const uint8_t *aDatagram, uint16_t aLength);

    Callbacks    &mCallbacks;
    Counters      mCounters;
    uint64_t      mRetryUs;
    uint64_t      mIdleTimeoutUs;
    bool          mConnected;
    SocketAddress mPeer;
    uint64_t      mLastRxUs;
    uint64_t      mSenderDeadline;
    ShimSender    mSender;
    ShimReceiver  mReceiver;
};

} // namespace NetRcp
} // namespace Posix
} // namespace ot

#endif // OT_POSIX_PLATFORM_NET_RCP_SHIM_TRANSPORT_HPP_
