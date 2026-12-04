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
 *   This file includes definitions for the network RCP interface: Spinel to a radio (RCP) bridge over the network.
 *
 *   The bridge (for example a microcontroller wired to the RCP's UART) dials the host and carries Spinel frames over
 *   one of two transports:
 *
 *   - `spinel+shim://<bind-address>:<port>[?retry-ms=N&idle-timeout-ms=N]`: UDP with a retry shim, for trusted links;
 *   - `spinel+quic://<bind-address>:<port>?quic-cert=<file>&quic-key=<file>&quic-peer-pin=<sha256-hex>
 *     [&idle-timeout-ms=N]`: QUIC with TLS 1.3, both certificates pinned.
 *
 *   A connection is a session: the bridge resets the RCP whenever a new connection comes up, which the Spinel driver
 *   sees as an RCP reset, and a new connection replaces the old one. See `README_NET_RCP.md`.
 */

#ifndef OT_POSIX_PLATFORM_NET_RCP_INTERFACE_HPP_
#define OT_POSIX_PLATFORM_NET_RCP_INTERFACE_HPP_

#include "openthread-posix-config.h"

#include "logger.hpp"
#include "net_rcp_transport.hpp"
#include "platform-posix.h"
#include "lib/spinel/spinel_interface.hpp"
#include "lib/url/url.hpp"

#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE
#include "net_rcp_shim_transport.hpp"
#endif
#if OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
#include "net_rcp_quic_transport.hpp"
#endif

#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE || OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE

namespace ot {
namespace Posix {

/**
 * Defines a network RCP interface to a network-attached Radio Co-processor (RCP) bridge.
 */
class NetRcpInterface : public ot::Spinel::SpinelInterface,
                        public Logger<NetRcpInterface>,
                        private NetRcp::Transport::Callbacks
{
public:
    static const char kLogModuleName[]; ///< Module name used for logging.

    /**
     * Initializes the object.
     *
     * @param[in] aRadioUrl  RadioUrl parsed from radio url.
     */
    explicit NetRcpInterface(const Url::Url &aRadioUrl);

    /**
     * Deinitializes the object.
     */
    ~NetRcpInterface(void);

    /**
     * Binds the socket, then waits until a bridge has connected.
     *
     * @param[in] aCallback         Callback on frame received.
     * @param[in] aCallbackContext  Callback context.
     * @param[in] aFrameBuffer      A reference to a `RxFrameBuffer` object.
     *
     * @retval OT_ERROR_NONE       The interface is initialized and a connection is up.
     * @retval OT_ERROR_ALREADY    The interface is already initialized.
     * @retval OT_ERROR_FAILED     Failed to initialize the interface.
     */
    otError Init(ReceiveFrameCallback aCallback, void *aCallbackContext, RxFrameBuffer &aFrameBuffer) override;

    /**
     * Binds the socket without waiting for a bridge.
     *
     * @param[in] aCallback         Callback on frame received.
     * @param[in] aCallbackContext  Callback context.
     * @param[in] aFrameBuffer      A reference to a `RxFrameBuffer` object.
     *
     * @retval OT_ERROR_NONE              The socket is bound.
     * @retval OT_ERROR_ALREADY           The interface is already initialized.
     * @retval OT_ERROR_INVALID_ARGS      The URL is not usable (address, port or key material).
     * @retval OT_ERROR_FAILED            The socket could not be bound.
     */
    otError Open(ReceiveFrameCallback aCallback, void *aCallbackContext, RxFrameBuffer &aFrameBuffer);

    /**
     * Deinitializes the interface: closes every connection and the socket.
     */
    void Deinit(void) override;

    /**
     * Sends a Spinel frame to the RCP through the bridge.
     *
     * @param[in] aFrame   A pointer to buffer containing the spinel frame to send.
     * @param[in] aLength  The length (number of bytes) in the frame.
     *
     * @retval OT_ERROR_NONE     The frame was handed to the transport, or dropped because no bridge is connected.
     * @retval OT_ERROR_NO_BUFS  The frame is longer than `NetRcp::kMaxFrameLength`.
     */
    otError SendFrame(const uint8_t *aFrame, uint16_t aLength) override;

    /**
     * Waits for a Spinel frame, running the transport's timers meanwhile.
     *
     * @param[in] aTimeoutUs  The timeout value in microseconds.
     *
     * @retval OT_ERROR_NONE             A spinel frame was received.
     * @retval OT_ERROR_RESPONSE_TIMEOUT No spinel frame was received within @p aTimeoutUs.
     */
    otError WaitForFrame(uint64_t aTimeoutUs) override;

    /**
     * Updates the file descriptor sets with the socket and lowers the timeout to the next timer.
     *
     * @param[in,out] aMainloopContext  A pointer to the mainloop context containing fd_sets.
     */
    void UpdateFdSet(void *aMainloopContext) override;

    /**
     * Reads the socket and runs the timers.
     *
     * @param[in] aMainloopContext  A pointer to the mainloop context containing fd_sets.
     */
    void Process(const void *aMainloopContext) override;

    /**
     * Returns the bus speed between the host and the radio.
     *
     * @returns 0: a network path has no fixed bus speed.
     */
    uint32_t GetBusSpeed(void) const override { return 0; }

    /**
     * Hardware resets the RCP: ends the connection, if any, and waits up to `reset-wait-ms` for the bridge to connect
     * again. The bridge resets the RCP on every new connection, so its reset notification follows.
     *
     * @retval OT_ERROR_NONE              A new connection is up.
     * @retval OT_ERROR_RESPONSE_TIMEOUT  No bridge connected within `reset-wait-ms`.
     * @retval OT_ERROR_NOT_IMPLEMENTED   `reset-wait-ms` is 0.
     */
    otError HardwareReset(void) override;

    /**
     * Returns the RCP interface metrics.
     *
     * @returns The RCP interface metrics.
     */
    const otRcpInterfaceMetrics *GetRcpInterfaceMetrics(void) const override { return &mInterfaceMetrics; }

    /**
     * Indicates whether a bridge is connected.
     *
     * @retval TRUE   A connection is up.
     * @retval FALSE  No connection.
     */
    bool IsConnected(void) const { return (mTransport != nullptr) && mTransport->IsConnected(); }

    /**
     * Returns the UDP port the socket is bound to.
     *
     * @returns The port, 0 before `Open()`.
     */
    uint16_t GetBoundPort(void) const { return mBoundPort; }

#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE
    /**
     * Returns the shim transport, for diagnostics and tests.
     *
     * @returns The shim transport.
     */
    const NetRcp::ShimTransport &GetShimTransport(void) const { return mShim; }
#endif

#if OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
    /**
     * Returns the QUIC transport, for diagnostics and tests.
     *
     * @returns The QUIC transport.
     */
    const NetRcp::QuicTransport &GetQuicTransport(void) const { return mQuic; }
#endif

    /**
     * Indicates whether or not the given interface matches this interface name.
     *
     * @param[in] aInterfaceName A pointer to the interface name.
     *
     * @retval TRUE   The given interface name matches this interface name.
     * @retval FALSE  The given interface name doesn't match this interface name.
     */
    static bool IsInterfaceNameMatch(const char *aInterfaceName);

private:
    static constexpr uint64_t kWaitLogIntervalUs = 10000000; ///< How often `Init()` logs that it waits.

    static constexpr uint32_t kDefaultIdleTimeoutMs    = 10000; ///< Default idle timeout.
    static constexpr uint32_t kDefaultShimRetryMs      = 5;     ///< Default shim retry interval.
    static constexpr uint32_t kDefaultResetWaitMs      = 15000; ///< Default wait for the bridge in `HardwareReset()`.
    static constexpr uint32_t kDefaultQuicInitialRttMs = 333;   ///< Default QUIC initial RTT (RFC 9002 kInitialRtt).

    // NetRcp::Transport::Callbacks
    void HandleFrame(const uint8_t *aFrame, uint16_t aLength) override;
    void HandleConnectionUp(const NetRcp::SocketAddress &aPeer) override;
    void HandleConnectionDown(void) override;
    void SendDatagram(const uint8_t *aDatagram, size_t aLength, const NetRcp::SocketAddress &aPeer) override;

    static uint64_t Now(void);
    otError         Bind(NetRcp::SocketAddress &aLocal);
    otError         ParseMs(const char *aName, uint32_t aDefault, uint32_t aMin, uint32_t aMax, uint32_t &aValue) const;
    void            ReceiveAll(void);
    void            RunTimers(void);
    void            WaitAndService(uint64_t aUntilUs);

    const Url::Url       &mRadioUrl;
    ReceiveFrameCallback  mReceiveFrameCallback;
    void                 *mReceiveFrameContext;
    RxFrameBuffer        *mReceiveFrameBuffer;
    otRcpInterfaceMetrics mInterfaceMetrics;
    int                   mSockFd;
    uint16_t              mBoundPort;
    uint64_t              mNextDeadlineUs;
    uint64_t              mResetWaitUs;
    bool                  mFrameDelivered;
    NetRcp::Transport    *mTransport;
#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE
    NetRcp::ShimTransport mShim;
#endif
#if OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
    NetRcp::QuicTransport mQuic;
#endif
};

} // namespace Posix
} // namespace ot

#endif // OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE || OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
#endif // OT_POSIX_PLATFORM_NET_RCP_INTERFACE_HPP_
