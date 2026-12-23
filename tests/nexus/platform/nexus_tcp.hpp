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

#ifndef OT_NEXUS_PLATFORM_NEXUS_TCP_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_TCP_HPP_

#include "openthread-core-config.h"

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

#include <deque>
#include <map>
#include <memory>
#include <stdint.h>
#include <unordered_map>
#include <vector>

#include <openthread/platform/tcp.h>

#include "nexus_scheduler.hpp"
#include "nexus_utils.hpp"
#include "common/locator.hpp"
#include "common/non_copyable.hpp"
#include "instance/instance.hpp"
#include "net/plat_tcp.hpp"

namespace ot {
namespace Nexus {

class Node;

/**
 * Implements an in-process deterministic `otPlatTcp` backend for Nexus simulations.
 */
class Tcp : public InstanceLocator, private NonCopyable
{
public:
    static constexpr uint16_t kDefaultMaxTxBufferSize = 4096; ///< Default per-connection TX buffer cap in bytes.

    /**
     * Initializes the Nexus platform TCP module.
     *
     * @param[in] aInstance  The OpenThread instance.
     */
    explicit Tcp(Instance &aInstance);

    /**
     * Destroys the Nexus platform TCP module and tears down any remaining state.
     */
    ~Tcp(void);

    /**
     * Resets all local listeners and connections, cancels pending scheduled TCP events for this node, and notifies any
     * connected remote peers with `OT_PLAT_TCP_DISCONNECT_REASON_RESET`.
     */
    void Reset(void);

    /**
     * Enables a platform TCP listener on this node.
     *
     * @param[in] aListener       The TCP listener handle.
     * @param[in] aLocalSockAddr  The local socket address to listen on.
     *
     * @retval kErrorNone     Successfully enabled the listener.
     * @retval kErrorAlready  An overlapping listener is already active on this node.
     * @retval kErrorFailed   The node is powered off or @p aLocalSockAddr has port zero.
     */
    Error EnableListener(otPlatTcpListener &aListener, const Ip6::PlatTcp::SockAddr &aLocalSockAddr);

    /**
     * Disables a previously enabled platform TCP listener on this node.
     *
     * @param[in] aListener  The TCP listener handle.
     */
    void DisableListener(otPlatTcpListener &aListener);

    /**
     * Initiates an outbound platform TCP connection from this node.
     *
     * @param[in] aConn           The TCP connection handle.
     * @param[in] aPeerSockAddr   The peer socket address.
     * @param[in] aLocalSockAddr  The optional local socket address to bind to, or `nullptr`.
     *
     * @retval kErrorNone    Successfully initiated the connection.
     * @retval kErrorFailed  The node is powered off, peer port is zero, or @p aConn is already active.
     */
    Error Connect(otPlatTcpConnection          &aConn,
                  const Ip6::PlatTcp::SockAddr &aPeerSockAddr,
                  const Ip6::PlatTcp::SockAddr *aLocalSockAddr);

    /**
     * Notifies the platform that @p aConn has pending transmit data.
     *
     * @param[in] aConn  The TCP connection handle.
     */
    void NotifyTxPending(otPlatTcpConnection &aConn);

    /**
     * Copies up to @p aLength bytes into the platform transmit buffer for @p aConn.
     *
     * @param[in] aConn    The TCP connection handle.
     * @param[in] aBuffer  A pointer to the data buffer to send.
     * @param[in] aLength  The length of @p aBuffer in bytes.
     *
     * @returns The number of bytes accepted for transmission.
     */
    uint16_t Send(otPlatTcpConnection &aConn, const uint8_t *aBuffer, uint16_t aLength);

    /**
     * Initiates graceful closure of @p aConn, flushing buffered transmit bytes to the peer before disconnecting.
     *
     * @param[in] aConn  The TCP connection handle.
     */
    void Close(otPlatTcpConnection &aConn);

    /**
     * Aborts @p aConn immediately without invoking any further callbacks on it and notifies the peer with reset.
     *
     * @param[in] aConn  The TCP connection handle.
     */
    void Abort(otPlatTcpConnection &aConn);

    /**
     * Sets the per-connection platform transmit buffer capacity in bytes for this node.
     *
     * Setting a smaller capacity forces partial writes from `otPlatTcpSend()` and exercises
     * `otPlatTcpNotifyTxPending()` / `otPlatTcpHandleTxReady()` backpressure as the peer drains data. Passing `0`
     * restores `kDefaultMaxTxBufferSize`.
     *
     * @param[in] aMaxSize  The maximum transmit buffer size in bytes (`0` to restore default).
     */
    void SetMaxTxBufferSize(uint16_t aMaxSize);

    /**
     * Gets the per-connection platform transmit buffer capacity in bytes for this node.
     *
     * @returns The maximum transmit buffer size in bytes.
     */
    uint16_t GetMaxTxBufferSize(void) const { return mMaxTxBufferSize; }

    /**
     * Pauses or resumes delivering incoming TCP stream data to this node's connections.
     *
     * @param[in] aPaused  `true` to pause RX delivery, `false` to resume.
     */
    void SetRxPaused(bool aPaused);

    /**
     * Indicates whether incoming TCP stream delivery is currently paused on this node.
     *
     * @retval TRUE   RX delivery is paused.
     * @retval FALSE  RX delivery is active.
     */
    bool IsRxPaused(void) const { return mRxPaused; }

private:
    static constexpr uint16_t kMaxRxChunkSize   = 1500;
    static constexpr uint16_t kEphemeralPortMin = 49152;
    static constexpr uint16_t kEphemeralPortMax = 65535;

    enum EndpointState : uint8_t
    {
        kStateConnecting,
        kStateConnectedPending,
        kStateConnected,
        kStateClosing,
    };

    struct ListenerEntry
    {
        otPlatTcpListener     *mListener;
        Ip6::PlatTcp::SockAddr mLocalSockAddr;
    };

    struct Endpoint
    {
        Tcp                      *mOwner = nullptr;
        uint64_t                  mId    = 0;
        otPlatTcpConnection      *mConn  = nullptr;
        EndpointState             mState = kStateConnecting;
        Ip6::PlatTcp::SockAddr    mLocalSockAddr;
        Ip6::PlatTcp::SockAddr    mPeerSockAddr;
        uint32_t                  mPeerNodeId          = kInvalidNodeId;
        uint64_t                  mPeerEndpointId      = 0;
        bool                      mTxNotifyPending     = false;
        bool                      mDisconnectScheduled = false;
        otPlatTcpDisconnectReason mDisconnectReason    = OT_PLAT_TCP_DISCONNECT_REASON_CLOSED;
        std::deque<uint8_t>       mTxBuffer;
        Scheduler::EventId        mConnectEventId    = Scheduler::kInvalidEventId;
        Scheduler::EventId        mConnectedEventId  = Scheduler::kInvalidEventId;
        Scheduler::EventId        mTxReadyEventId    = Scheduler::kInvalidEventId;
        Scheduler::EventId        mRxEventId         = Scheduler::kInvalidEventId;
        Scheduler::EventId        mDisconnectEventId = Scheduler::kInvalidEventId;
    };

    static bool      ListenersOverlap(const Ip6::PlatTcp::SockAddr &aFirst, const Ip6::PlatTcp::SockAddr &aSecond);
    static void      CancelEvent(Scheduler &aScheduler, Scheduler::EventId &aEventId);
    static void      CancelEndpointEvents(Endpoint &aEndpoint, Scheduler &aScheduler);
    static Endpoint *FindPeerEndpoint(const Endpoint &aEndpoint, Node *&aOutPeerNode);
    static void      ScheduleConnect(Endpoint &aEndpoint);
    static void      ScheduleConnected(Endpoint &aEndpoint);
    static void      ScheduleTxReady(Endpoint &aEndpoint);
    static void      ScheduleRx(Endpoint &aEndpoint);
    static void      ScheduleDisconnect(Endpoint &aEndpoint, otPlatTcpDisconnectReason aReason);

    static void HandleConnectEvent(void *aContext);
    static void HandleConnectedEvent(void *aContext);
    static void HandleTxReadyEvent(void *aContext);
    static void HandleRxEvent(void *aContext);
    static void HandleDisconnectEvent(void *aContext);

    otPlatTcpListener *FindMatchingListener(const Ip6::PlatTcp::SockAddr &aDestSockAddr) const;
    uint16_t           AllocateEphemeralPort(void);
    void               SelectSourceAddress(const Ip6::Address &aPeerAddress, Ip6::Address &aOutAddress) const;

    Endpoint &CreateEndpoint(otPlatTcpConnection          &aConn,
                             const Ip6::PlatTcp::SockAddr &aLocalSockAddr,
                             const Ip6::PlatTcp::SockAddr &aPeerSockAddr);
    Endpoint *FindEndpoint(uint64_t aEndpointId);
    Endpoint *FindEndpoint(otPlatTcpConnection &aConn);
    void      RemoveEndpoint(Endpoint &aEndpoint);

    void HandleConnectEvent(Endpoint &aEndpoint);
    void HandleConnectedEvent(Endpoint &aEndpoint);
    void HandleTxReadyEvent(Endpoint &aEndpoint);
    void HandleRxEvent(Endpoint &aEndpoint);
    void HandleDisconnectEvent(Endpoint &aEndpoint);

    Node       &GetNode(void);
    const Node &GetNode(void) const;

    std::vector<ListenerEntry>                          mListeners;
    std::map<uint64_t, std::unique_ptr<Endpoint>>       mEndpoints;
    std::unordered_map<otPlatTcpConnection *, uint64_t> mConnMap;
    uint64_t                                            mNextEndpointId;
    uint16_t                                            mMaxTxBufferSize;
    uint16_t                                            mNextEphemeralPort;
    bool                                                mRxPaused;
};

} // namespace Nexus
} // namespace ot

#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

#endif // OT_NEXUS_PLATFORM_NEXUS_TCP_HPP_
