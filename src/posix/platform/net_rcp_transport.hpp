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
 *   This file includes definitions shared by the network RCP transports (the retry shim and QUIC).
 *
 *   A transport holds at most one connection to the radio bridge; a connection is a session (the bridge resets the
 *   RCP whenever one comes up), and a new connection replaces the old one. The owner (`NetRcpInterface`) reads the
 *   socket, passes every datagram in, runs the transport's timers and sends what the transport asks it to send.
 */

#ifndef OT_POSIX_PLATFORM_NET_RCP_TRANSPORT_HPP_
#define OT_POSIX_PLATFORM_NET_RCP_TRANSPORT_HPP_

#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

#include <openthread/error.h>

namespace ot {
namespace Posix {
namespace NetRcp {

/**
 * Largest datagram either transport accepts. A shim datagram is at most a 9-byte header and a `kMaxFrameLength`
 * frame; QUIC advertises this as its `max_udp_payload_size`. Larger datagrams are dropped.
 */
static constexpr size_t kMaxDatagramLength = 2048;

/**
 * Returns the monotonic time that the network RCP interface and its transports run on.
 *
 * @returns The time in microseconds.
 */
uint64_t MonotonicNowUs(void);

/**
 * A UDP peer address.
 */
struct SocketAddress
{
    /**
     * Indicates whether two addresses have the same IP address and port.
     *
     * @param[in] aOther  The other address.
     *
     * @retval TRUE   Same address and port.
     * @retval FALSE  Different.
     */
    bool Equals(const SocketAddress &aOther) const;

    /**
     * Writes the address as text (`a.b.c.d:port` or `[v6]:port`).
     *
     * @param[out] aBuffer  The output buffer.
     * @param[in]  aSize    The size of @p aBuffer.
     *
     * @returns @p aBuffer.
     */
    const char *ToString(char *aBuffer, size_t aSize) const;

    struct sockaddr_storage mAddress; ///< The address.
    socklen_t               mLength;  ///< The length of `mAddress` in use.
};

/**
 * A transport: one connection at a time over the owner's UDP socket.
 */
class Transport
{
public:
    /**
     * What a transport needs from its owner.
     */
    class Callbacks
    {
    public:
        /**
         * Delivers a Spinel frame from the bridge.
         *
         * @param[in] aFrame   The frame; valid only during the call.
         * @param[in] aLength  The frame length.
         */
        virtual void HandleFrame(const uint8_t *aFrame, uint16_t aLength) = 0;

        /**
         * Reports that a connection came up (replacing any previous one).
         *
         * @param[in] aPeer  The bridge's address.
         */
        virtual void HandleConnectionUp(const SocketAddress &aPeer) = 0;

        /**
         * Reports that the connection ended (idle timeout, closed by the bridge or failed).
         */
        virtual void HandleConnectionDown(void) = 0;

        /**
         * Sends a datagram on the owner's socket. A failed send is a datagram lost on the wire.
         *
         * @param[in] aDatagram  The datagram.
         * @param[in] aLength    The datagram length.
         * @param[in] aPeer      The destination.
         */
        virtual void SendDatagram(const uint8_t *aDatagram, size_t aLength, const SocketAddress &aPeer) = 0;

    protected:
        ~Callbacks(void) = default;
    };

    /**
     * Handles a datagram received on the owner's socket.
     *
     * @param[in] aDatagram  The datagram.
     * @param[in] aLength    The datagram length.
     * @param[in] aPeer      The source.
     * @param[in] aNowUs     The current time in microseconds.
     */
    virtual void HandleDatagram(const uint8_t       *aDatagram,
                                size_t               aLength,
                                const SocketAddress &aPeer,
                                uint64_t             aNowUs) = 0;

    /**
     * Sends a Spinel frame on the connection.
     *
     * @param[in] aFrame   The frame.
     * @param[in] aLength  The frame length, 1 to `kMaxFrameLength`.
     * @param[in] aNowUs   The current time in microseconds.
     *
     * @retval OT_ERROR_NONE           The frame was queued.
     * @retval OT_ERROR_INVALID_STATE  No connection is up.
     * @retval OT_ERROR_NO_BUFS        The transport's send buffer is full.
     * @retval OT_ERROR_INVALID_ARGS   The frame is empty or too long.
     */
    virtual otError SendFrame(const uint8_t *aFrame, uint16_t aLength, uint64_t aNowUs) = 0;

    /**
     * Runs the transport's timers.
     *
     * @param[in] aNowUs  The current time in microseconds.
     *
     * @returns The next deadline in microseconds, or `UINT64_MAX`.
     */
    virtual uint64_t Process(uint64_t aNowUs) = 0;

    /**
     * Indicates whether a connection is up.
     *
     * @retval TRUE   A connection is up.
     * @retval FALSE  No connection.
     */
    virtual bool IsConnected(void) const = 0;

    /**
     * Ends the connection, if any, without reporting it. Datagrams from its peer are dropped from then on; only a new
     * connection is accepted.
     *
     * @param[in] aNowUs  The current time in microseconds.
     */
    virtual void Disconnect(uint64_t aNowUs) = 0;

    /**
     * Closes the connection without reporting it and releases what the transport holds.
     */
    virtual void Deinit(void) = 0;

protected:
    ~Transport(void) = default;
};

} // namespace NetRcp
} // namespace Posix
} // namespace ot

#endif // OT_POSIX_PLATFORM_NET_RCP_TRANSPORT_HPP_
