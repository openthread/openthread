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
 *   This file includes definitions for the unified `Ip6::TcpService` facade.
 */

#ifndef OT_CORE_NET_TCP6_SERVICE_HPP_
#define OT_CORE_NET_TCP6_SERVICE_HPP_

#include "openthread-core-config.h"

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE

#include "common/callback.hpp"
#include "common/clearable.hpp"
#include "common/linked_list.hpp"
#include "common/locator.hpp"
#include "common/message.hpp"
#include "common/message_allocator.hpp"
#include "common/non_copyable.hpp"
#include "common/owned_ptr.hpp"
#include "common/pool.hpp"
#include "common/tasklet.hpp"
#include "net/ip6_address.hpp"
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
#include "net/plat_tcp.hpp"
#endif
#include "net/socket.hpp"
#include "net/udp6.hpp"

namespace ot {
namespace Ip6 {

/**
 * @addtogroup core-tcp
 *
 * @brief
 *   This module includes definitions for the unified TCP service facade (`Ip6::TcpService`).
 *
 * @{
 */

/**
 * Implements the unified TCP service facade managing pooled opaque connections and servers across TCP backends.
 */
class TcpService : public InstanceLocator,
                   public MessageAllocator<TcpService, 0, Message::kTypeOther>,
                   private NonCopyable
{
    static_assert(OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS <= OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS,
                  "OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS must not exceed "
                  "OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS");
    static_assert(OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_RX_WINDOW > 0,
                  "OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_RX_WINDOW must be positive");
    static_assert(OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_TX_QUEUE > 0,
                  "OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_TX_QUEUE must be positive");

public:
    static constexpr uint16_t kMaxConnections              = OPENTHREAD_CONFIG_TCP_MAX_CONNECTIONS;
    static constexpr uint16_t kMaxServers                  = OPENTHREAD_CONFIG_TCP_MAX_SERVERS;
    static constexpr uint16_t kReservedInternalConnections = OPENTHREAD_CONFIG_TCP_RESERVED_INTERNAL_CONNECTIONS;
    static constexpr uint16_t kMaxExternalConnections      = kMaxConnections - kReservedInternalConnections;
    static constexpr uint32_t kDefaultMaxRxWindow          = OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_RX_WINDOW;
    static constexpr uint32_t kDefaultMaxTxQueue           = OPENTHREAD_CONFIG_TCP_DEFAULT_MAX_TX_QUEUE;

    static constexpr uint32_t kSendMore = 1 << 0; ///< Coalesce/defer flush send flag.

    class Connection;
    class Server;

    /**
     * Defines the TCP backend engine used by a connection or server.
     */
    enum Backend : uint8_t
    {
        kBackendPlatTcp, ///< Platform TCP (`Ip6::PlatTcp`).
        kBackendNative,  ///< Native C++ TCP engine.
    };

    /**
     * Defines TCP connection events.
     */
    enum Event : uint8_t
    {
        kEventConnected,    ///< Connection established.
        kEventReceive,      ///< Received data available.
        kEventPeerClosed,   ///< Peer closed its send half.
        kEventSendReady,    ///< TX queue space available.
        kEventDisconnected, ///< Connection terminated (terminal event).
    };

    /**
     * Defines reasons for a TCP connection disconnection.
     */
    enum DisconnectReason : uint8_t
    {
        kDisconnectReasonNone,     ///< Active / not disconnected.
        kDisconnectReasonClosed,   ///< Gracefully closed.
        kDisconnectReasonRefused,  ///< Refused by peer.
        kDisconnectReasonReset,    ///< Reset by peer.
        kDisconnectReasonTimedOut, ///< Timed out.
        kDisconnectReasonAborted,  ///< Aborted locally.
        kDisconnectReasonNoBufs,   ///< Buffer allocation failure.
        kDisconnectReasonError,    ///< Other error.
    };

    /**
     * Defines actions returned from an accept callback.
     */
    enum AcceptAction : uint8_t
    {
        kAcceptActionAccept, ///< Accept the incoming connection.
        kAcceptActionDefer,  ///< Defer the incoming connection.
        kAcceptActionRefuse, ///< Refuse the incoming connection.
    };

    /**
     * Callback function pointer for TCP connection events.
     *
     * @param[in] aConn     The TCP connection handle.
     * @param[in] aEvent    The TCP event.
     * @param[in] aContext  Application-specific context pointer.
     */
    typedef void (*EventCallback)(Connection *aConn, Event aEvent, void *aContext);

    /**
     * Callback function pointer for incoming TCP server connections.
     *
     * @param[in] aServer   The TCP server handle.
     * @param[in] aConn     The candidate TCP connection handle.
     * @param[in] aPeer     The peer's IPv6 socket address.
     * @param[in] aContext  Application-specific context pointer.
     *
     * @returns The action describing whether to accept, defer, or refuse the incoming connection.
     */
    typedef AcceptAction (*AcceptCallback)(Server *aServer, Connection *aConn, const SockAddr *aPeer, void *aContext);

    /**
     * Represents outbound connection configuration.
     */
    struct ConnectConfig : public Clearable<ConnectConfig>
    {
        /**
         * Gets the peer socket address.
         *
         * @returns The peer socket address.
         */
        SockAddr &GetPeerAddr(void) { return mPeerAddr; }

        /**
         * Gets the peer socket address.
         *
         * @returns The peer socket address.
         */
        const SockAddr &GetPeerAddr(void) const { return mPeerAddr; }

        /**
         * Gets the optional local socket address.
         *
         * @returns The local socket address.
         */
        SockAddr &GetLocalAddr(void) { return mLocalAddr; }

        /**
         * Gets the optional local socket address.
         *
         * @returns The local socket address.
         */
        const SockAddr &GetLocalAddr(void) const { return mLocalAddr; }

        /**
         * Gets the network interface identifier.
         *
         * @returns The network interface identifier.
         */
        NetifIdentifier GetNetif(void) const { return mNetif; }

        /**
         * Sets the network interface identifier.
         *
         * @param[in] aNetif  The network interface identifier.
         */
        void SetNetif(NetifIdentifier aNetif) { mNetif = aNetif; }

        /**
         * Gets the optional initial data message.
         *
         * @returns The initial data message, or `nullptr`.
         */
        Message *GetInitialData(void) const { return mInitialData; }

        /**
         * Gets the optional message settings pointer.
         *
         * @returns The message settings pointer, or `nullptr` to use `Message::Settings::GetDefault()`.
         */
        const Message::Settings *GetMessageSettings(void) const { return mMessageSettings; }

        SockAddr        mPeerAddr;    ///< Peer IPv6 address and port (port MUST be non-zero).
        SockAddr        mLocalAddr;   ///< Optional local IPv6 address and port (zero for auto).
        NetifIdentifier mNetif;       ///< Network interface identifier (`kNetifUnspecified` for default).
        EventCallback   mCallback;    ///< Connection event callback (may be `nullptr`).
        void           *mContext;     ///< Context pointer passed to `mCallback`.
        Message        *mInitialData; ///< Optional initial payload (ownership transfers on `kErrorNone`).
        uint32_t        mMaxRxWindow; ///< Maximum RX window in bytes (`0` uses stack default).
        uint32_t        mMaxTxQueue;  ///< Maximum TX queue cap in bytes (`0` uses stack default).
        const Message::Settings
            *mMessageSettings; ///< Optional message settings (`nullptr` uses default secure/normal).
        bool mNoDelay;         ///< TRUE to disable Nagle's algorithm (`TCP_NODELAY`).
    };

    /**
     * Represents server (listener) configuration.
     */
    struct ServerConfig : public Clearable<ServerConfig>
    {
        /**
         * Gets the local socket address to listen on.
         *
         * @returns The local socket address.
         */
        SockAddr &GetLocalAddr(void) { return mLocalAddr; }

        /**
         * Gets the local socket address to listen on.
         *
         * @returns The local socket address.
         */
        const SockAddr &GetLocalAddr(void) const { return mLocalAddr; }

        /**
         * Gets the network interface identifier.
         *
         * @returns The network interface identifier.
         */
        NetifIdentifier GetNetif(void) const { return mNetif; }

        /**
         * Sets the network interface identifier.
         *
         * @param[in] aNetif  The network interface identifier.
         */
        void SetNetif(NetifIdentifier aNetif) { mNetif = aNetif; }

        SockAddr        mLocalAddr;      ///< Local IPv6 address and port to listen on (port MUST be non-zero).
        NetifIdentifier mNetif;          ///< Network interface identifier (`kNetifUnspecified` for default).
        AcceptCallback  mAcceptCallback; ///< Incoming connection accept callback (MUST NOT be `nullptr`).
        void           *mContext;        ///< Context pointer passed to `mAcceptCallback`.
        uint32_t        mMaxRxWindow;    ///< Maximum RX window for accepted connections (`0` uses stack default).
        uint32_t        mMaxTxQueue;     ///< Maximum TX queue cap for accepted connections (`0` uses stack default).
        uint16_t        mBacklog;        ///< Maximum pending incoming connections (`0` uses stack default).
        bool            mAllowFastOpen;  ///< TRUE to allow passive TCP Fast Open (`false` when zero-initialized).
    };

    /**
     * Represents live connection status and queue metrics.
     */
    struct ConnectionInfo : public Clearable<ConnectionInfo>
    {
        /**
         * Gets the local socket address.
         *
         * @returns The local socket address.
         */
        SockAddr &GetLocalAddr(void) { return mLocalAddr; }

        /**
         * Gets the local socket address.
         *
         * @returns The local socket address.
         */
        const SockAddr &GetLocalAddr(void) const { return mLocalAddr; }

        /**
         * Gets the peer socket address.
         *
         * @returns The peer socket address.
         */
        SockAddr &GetPeerAddr(void) { return mPeerAddr; }

        /**
         * Gets the peer socket address.
         *
         * @returns The peer socket address.
         */
        const SockAddr &GetPeerAddr(void) const { return mPeerAddr; }

        /**
         * Gets the disconnect reason.
         *
         * @returns The disconnect reason.
         */
        DisconnectReason GetDisconnectReason(void) const { return mDisconnectReason; }

        /**
         * Sets the disconnect reason.
         *
         * @param[in] aReason  The disconnect reason.
         */
        void SetDisconnectReason(DisconnectReason aReason) { mDisconnectReason = aReason; }

        SockAddr         mLocalAddr;        ///< Local IPv6 address and port.
        SockAddr         mPeerAddr;         ///< Peer IPv6 address and port.
        DisconnectReason mDisconnectReason; ///< Disconnection reason (`kDisconnectReasonNone` while active).
        uint16_t         mMss;              ///< Effective Maximum Segment Size in bytes (`0` if unavailable).
        uint32_t         mTxQueuedBytes;    ///< Unsent bytes currently queued in the TX queue.
        uint32_t         mTxInFlightBytes;  ///< Sent but unacknowledged bytes in flight (`0` if unavailable).
        uint32_t         mTxFreeBytes;      ///< Remaining TX queue capacity in bytes.
        uint32_t         mRxQueuedBytes;    ///< Unread bytes currently buffered in the RX queue.
        uint32_t         mRxWindowBytes;    ///< Effective available RX window in bytes.
        uint32_t         mSrttMs;           ///< Smoothed round-trip time estimate in milliseconds (`0` if unknown).
    };

    /**
     * Represents an opaque pooled TCP connection.
     */
    class Connection : public InstanceLocatorInit, public LinkedListEntry<Connection>, private NonCopyable
    {
        friend class TcpService;
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
        friend class Server;
#endif
        friend class Pool<Connection, kMaxConnections>;
        friend class LinkedList<Connection>;
        friend class LinkedListEntry<Connection>;

    public:
        /**
         * Sets or updates the event callback and context.
         *
         * @param[in] aCallback  The event callback function pointer (may be `nullptr`).
         * @param[in] aContext   The context pointer passed to @p aCallback.
         */
        void SetCallback(EventCallback aCallback, void *aContext);

        /**
         * Enqueues a `Message` for transmission.
         *
         * Ownership of @p aMessage transfers to `TcpService` only when `kErrorNone` is returned.
         *
         * @param[in] aMessage  The message to transmit.
         * @param[in] aFlags    Send flags (`kSendMore` or `0`).
         *
         * @retval kErrorNone          Successfully queued @p aMessage (ownership transferred).
         * @retval kErrorInvalidArgs   @p aFlags is invalid.
         * @retval kErrorInvalidState  Connection is not connected or send is shut down.
         * @retval kErrorNoBufs        Insufficient TX queue capacity remaining.
         */
        Error SendMessage(Message &aMessage, uint32_t aFlags);

        /**
         * Copies bytes into the connection transmit queue.
         *
         * @param[in]  aData     Pointer to bytes to send.
         * @param[in]  aLength   Number of bytes to send.
         * @param[in]  aFlags    Send flags (`kSendMore` or `0`).
         * @param[out] aWritten  Optional pointer to output bytes accepted (may be `nullptr`).
         *
         * @retval kErrorNone          Successfully queued bytes.
         * @retval kErrorInvalidArgs   Invalid pointer or flags.
         * @retval kErrorInvalidState  Connection is not connected or send is shut down.
         * @retval kErrorNoBufs        TX queue is full or no message buffers available.
         */
        Error Send(const uint8_t *aData, uint16_t aLength, uint32_t aFlags, uint16_t *aWritten);

        /**
         * Gets a read-only pointer to the buffered received stream message.
         *
         * Unread stream bytes start at offset `0` and extend to `GetLength()`.
         *
         * @returns A pointer to the received `Message`, or `nullptr` if no data is buffered.
         */
        const Message *GetRxMessage(void) const;

        /**
         * Consumes bytes from the head of the receive stream.
         *
         * @param[in] aLength  Number of bytes to consume.
         *
         * @retval kErrorNone          Successfully consumed @p aLength bytes.
         * @retval kErrorInvalidArgs   @p aLength exceeds currently buffered RX length.
         * @retval kErrorInvalidState  Connection is not attached.
         */
        Error ConsumeRx(uint16_t aLength);

        /**
         * Reads and consumes bytes from the head of the receive stream into @p aBuffer.
         *
         * @param[out] aBuffer     Destination buffer.
         * @param[in]  aMaxLength  Maximum number of bytes to read.
         *
         * @returns Number of bytes copied and consumed.
         */
        uint16_t Read(uint8_t *aBuffer, uint16_t aMaxLength);

        /**
         * Shuts down the send half of the connection.
         *
         * @retval kErrorNone          Successfully initiated send shutdown.
         * @retval kErrorInvalidState  Connection is not connected or send is already shut down.
         */
        Error ShutdownSend(void);

        /**
         * Gracefully closes the connection (fire-and-forget; immediately detaches caller).
         */
        void Close(void);

        /**
         * Forcefully aborts the connection (fire-and-forget; immediately detaches caller).
         */
        void Abort(void);

        /**
         * Enables or disables Nagle's algorithm (`TCP_NODELAY`).
         *
         * @param[in] aEnable  TRUE to disable Nagle's algorithm, FALSE otherwise.
         *
         * @retval kErrorNone          Successfully updated option.
         * @retval kErrorInvalidState  Connection is not active.
         */
        Error SetNoDelay(bool aEnable);

        /**
         * Configures TCP keep-alive probes.
         *
         * @param[in] aEnable      TRUE to enable keep-alive, FALSE to disable.
         * @param[in] aIdleMs      Idle time in milliseconds before first probe.
         * @param[in] aIntervalMs  Interval in milliseconds between probes.
         * @param[in] aCount       Maximum unacknowledged probes before timeout.
         *
         * @retval kErrorNone          Successfully updated keep-alive settings.
         * @retval kErrorInvalidArgs   @p aEnable is TRUE with a zero parameter.
         * @retval kErrorInvalidState  Connection is not active.
         */
        Error SetKeepAlive(bool aEnable, uint32_t aIdleMs, uint32_t aIntervalMs, uint8_t aCount);

        /**
         * Sets the maximum receive window size in bytes.
         *
         * @param[in] aMaxWindow  Maximum receive window in bytes (MUST be non-zero).
         *
         * @retval kErrorNone          Successfully updated maximum receive window.
         * @retval kErrorInvalidArgs   @p aMaxWindow is zero.
         * @retval kErrorInvalidState  Connection is not active.
         */
        Error SetRxWindowMax(uint32_t aMaxWindow);

        /**
         * Retrieves live connection information and queue accounting.
         *
         * @param[out] aInfo  Reference to populate with connection info.
         *
         * @retval kErrorNone          Successfully populated @p aInfo.
         * @retval kErrorInvalidState  Connection is not attached.
         */
        Error GetInfo(ConnectionInfo &aInfo) const;

        /**
         * Gets the effective message settings configured for internal sends on this connection.
         *
         * @returns The effective `Message::Settings`.
         */
        Message::Settings GetMessageSettings(void) const
        {
            return Message::Settings(mLinkSecurityEnabled ? kWithLinkSecurity : kNoLinkSecurity,
                                     static_cast<Message::Priority>(mMessagePriority));
        }

    private:
        enum State : uint8_t
        {
            kStateUnused,
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
            kStateAccepting,
#endif
            kStateConnecting,
            kStateConnected,
            kStateClosing,
            kStateDisconnected,
        };

        static constexpr uint8_t kPendingSendReady  = 1 << 0;
        static constexpr uint8_t kPendingDisconnect = 1 << 1;
        static constexpr uint8_t kPendingReceive    = 1 << 2;
        static constexpr uint8_t kPendingConnected  = 1 << 3;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        static constexpr uint8_t kPendingFlushCorked = 1 << 4;
#endif

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        class PlatConnection : public PlatTcp::Connection
        {
        public:
            PlatConnection(Instance &aInstance, TcpService::Connection &aOwner)
                : PlatTcp::Connection(aInstance, HandleEvent, HandleDelete)
                , mOwner(aOwner)
            {
            }

            TcpService::Connection &GetOwner(void) { return mOwner; }

        private:
            static void HandleEvent(PlatTcp::Connection &aConn, PlatTcp::Connection::Event aEvent);
            static void HandleDelete(PlatTcp::Connection &aConn);

            TcpService::Connection &mOwner;
        };

        union PlatConnHolder
        {
            PlatConnHolder(void) {}
            ~PlatConnHolder(void) {}

            PlatConnection mConn;
        };
#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

        Connection(void);
        ~Connection(void);

        void Init(Instance &aInstance);
        void ResetState(void);
        void PrepareOutbound(const ConnectConfig &aConfig, Backend aBackend, bool aIsInternal);
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
        void PrepareIncoming(const Server &aServer, const SockAddr &aPeerAddr);
#endif

        Backend GetBackend(void) const
        {
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE && OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
            return static_cast<Backend>(mBackend);
#elif OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
            return kBackendPlatTcp;
#else
            return kBackendNative;
#endif
        }

        void SetBackend(Backend aBackend)
        {
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE && OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
            mBackend = aBackend;
#else
            OT_UNUSED_VARIABLE(aBackend);
#endif
        }

        uint32_t GetTxQueuedBytes(void) const;
        uint32_t GetTxFreeBytes(void) const;
        uint32_t GetRxQueuedBytes(void) const;
        bool     IsBackendOwned(void) const;
        bool     HasPendingFlag(uint8_t aFlag) const { return (mPendingFlags & aFlag) != 0; }
        void     SetPendingFlag(uint8_t aFlag);
        void     ClearPendingFlag(uint8_t aFlag) { mPendingFlags &= static_cast<uint8_t>(~aFlag); }

        void FreeTxBuffers(void);
        void EmitEvent(Event aEvent);
        void EmitDisconnected(void);
        void TryReclaim(void);

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        void FlushCorkedTx(void);
        void SendToPlatTcp(OwnedPtr<Message> &&aMessage, uint16_t aLength);
        void HandlePlatEvent(PlatTcp::Connection::Event aEvent);
        void HandlePlatConnected(void);
        void HandlePlatSendDone(void);
        void HandlePlatReceive(void);
        void HandlePlatDisconnected(void);
        void HandlePlatDelete(void);
#endif

        static_assert(Message::kNumPriorities <= (1u << 2), "mMessagePriority bitfield cannot store all priorities");
        static_assert(kBackendNative < (1u << 1), "mBackend bitfield cannot store all backends");

        Connection      *mNext;
        State            mState;
        DisconnectReason mDisconnectReason;
        NetifIdentifier  mNetif;
        uint8_t          mPendingFlags;
        uint8_t          mProcessingFlags;
        uint8_t          mKeepAliveCount;
        bool             mIsInternal : 1;
        bool             mAppAttached : 1;
        bool             mInCallback : 1;
        bool             mInApiCall : 1;
        bool             mSendShutdown : 1;
        bool             mNoDelay : 1;
        bool             mKeepAliveEnabled : 1;
        bool             mLinkSecurityEnabled : 1;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        bool mPlatConnConstructed : 1;
        bool mPlatOwned : 1;
#endif
        uint8_t mMessagePriority : 2;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE && OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
        uint8_t mBackend : 1;
#endif
        uint16_t                mLocalPort;
        uint16_t                mPeerPort;
        OwnedPtr<Message>       mInitialData;
        Callback<EventCallback> mCallback;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        OwnedPtr<Message> mDeferredRxMessage;
        MessageQueue      mCorkedTxQueue;
        uint32_t          mCorkedTxBytes;
        uint32_t          mBackendTxQueuedBytes;
#endif
        uint32_t mMaxRxWindow;
        uint32_t mMaxTxQueue;
        uint32_t mKeepAliveIdleMs;
        uint32_t mKeepAliveIntervalMs;
        Address  mLocalAddress;
        Address  mPeerAddress;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        PlatConnHolder mPlatConn;
#endif
    };

#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    /**
     * Represents an opaque pooled TCP server (listener).
     */
    class Server : public InstanceLocatorInit, public LinkedListEntry<Server>, private NonCopyable
    {
        friend class TcpService;
        friend class Connection;
        friend class Pool<Server, kMaxServers>;
        friend class LinkedList<Server>;
        friend class LinkedListEntry<Server>;

    public:
        /**
         * Stops listening for new incoming connections (fire-and-forget; immediately detaches caller).
         */
        void Stop(void);

    private:
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        class PlatListener : public PlatTcp::Listener
        {
        public:
            PlatListener(Instance &aInstance, Server &aOwner)
                : PlatTcp::Listener(aInstance, HandleAccept, HandleDelete)
                , mOwner(aOwner)
            {
            }

            Server &GetOwner(void) { return mOwner; }

        private:
            static PlatTcp::Connection *HandleAccept(PlatTcp::Listener       &aListener,
                                                     const PlatTcp::SockAddr &aPeerSockAddr);
            static void                 HandleDelete(PlatTcp::Listener &aListener);

            Server &mOwner;
        };

        union PlatListenerHolder
        {
            PlatListenerHolder(void) {}
            ~PlatListenerHolder(void) {}

            PlatListener mListener;
        };
#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

        Server(void);
        ~Server(void);

        void Init(Instance &aInstance);
        void ResetState(void);
        bool IsBackendOwned(void) const;
        void TryReclaim(void);

        Backend GetBackend(void) const
        {
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE && OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
            return static_cast<Backend>(mBackend);
#elif OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
            return kBackendPlatTcp;
#else
            return kBackendNative;
#endif
        }

        void SetBackend(Backend aBackend)
        {
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE && OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
            mBackend = aBackend;
#else
            OT_UNUSED_VARIABLE(aBackend);
#endif
        }

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        PlatTcp::Connection *HandlePlatAccept(const PlatTcp::SockAddr &aPeerSockAddr);
        void                 HandlePlatDelete(void);
#endif

        Server         *mNext;
        NetifIdentifier mNetif;
        bool            mIsInternal : 1;
        bool            mAppAttached : 1;
        bool            mInCallback : 1;
        bool            mAllowFastOpen : 1;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        bool mPlatListenerConstructed : 1;
        bool mPlatOwned : 1;
#endif
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE && OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
        uint8_t mBackend : 1;
#endif
        uint16_t                 mLocalPort;
        uint16_t                 mBacklog;
        Callback<AcceptCallback> mAcceptCallback;
        uint32_t                 mMaxRxWindow;
        uint32_t                 mMaxTxQueue;
        Address                  mLocalAddress;
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
        PlatListenerHolder mPlatListener;
#endif
    };
#endif // OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0

    /**
     * Initializes the `TcpService`.
     *
     * @param[in] aInstance  The OpenThread instance.
     */
    explicit TcpService(Instance &aInstance);

    /**
     * Destroys the `TcpService` and cleans up any remaining state.
     */
    ~TcpService(void);

    /**
     * Initiates an external outbound TCP connection.
     *
     * @param[in]  aConfig      The connection configuration.
     * @param[out] aConnection  Pointer to output the allocated connection handle.
     *
     * @retval kErrorNone            Successfully initiated the connection.
     * @retval kErrorInvalidArgs     Invalid configuration parameter.
     * @retval kErrorNoBufs          No external connection slot available or `mInitialData` exceeds `mMaxTxQueue`.
     * @retval kErrorNotImplemented  Selected backend is not implemented.
     * @retval kErrorFailed          Backend failed to initiate connection.
     */
    Error Connect(const ConnectConfig &aConfig, Connection *&aConnection)
    {
        return Connect(aConfig, aConnection, /* aIsInternal */ false);
    }

    /**
     * Initiates an internal protocol outbound TCP connection (may use reserved internal slots).
     *
     * @param[in]  aConfig      The connection configuration.
     * @param[out] aConnection  Pointer to output the allocated connection handle.
     *
     * @retval kErrorNone            Successfully initiated the connection.
     * @retval kErrorInvalidArgs     Invalid configuration parameter.
     * @retval kErrorNoBufs          No connection slot available or `mInitialData` exceeds `mMaxTxQueue`.
     * @retval kErrorNotImplemented  Selected backend is not implemented.
     * @retval kErrorFailed          Backend failed to initiate connection.
     */
    Error ConnectInternal(const ConnectConfig &aConfig, Connection *&aConnection)
    {
        return Connect(aConfig, aConnection, /* aIsInternal */ true);
    }

#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    /**
     * Starts an external TCP server listening for incoming connections.
     *
     * @param[in]  aConfig  The server configuration.
     * @param[out] aServer  Pointer to output the allocated server handle.
     *
     * @retval kErrorNone            Successfully started listening.
     * @retval kErrorInvalidArgs     Invalid configuration parameter.
     * @retval kErrorAlready         Overlapping server is already listening.
     * @retval kErrorNoBufs          No server slot available.
     * @retval kErrorNotImplemented  Selected backend is not implemented.
     * @retval kErrorFailed          Backend failed to start listener.
     */
    Error Listen(const ServerConfig &aConfig, Server *&aServer)
    {
        return Listen(aConfig, aServer, /* aIsInternal */ false);
    }

    /**
     * Starts an internal protocol TCP server (accepted connections may use reserved internal slots).
     *
     * @param[in]  aConfig  The server configuration.
     * @param[out] aServer  Pointer to output the allocated server handle.
     *
     * @retval kErrorNone            Successfully started listening.
     * @retval kErrorInvalidArgs     Invalid configuration parameter.
     * @retval kErrorAlready         Overlapping server is already listening.
     * @retval kErrorNoBufs          No server slot available.
     * @retval kErrorNotImplemented  Selected backend is not implemented.
     * @retval kErrorFailed          Backend failed to start listener.
     */
    Error ListenInternal(const ServerConfig &aConfig, Server *&aServer)
    {
        return Listen(aConfig, aServer, /* aIsInternal */ true);
    }
#endif // OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0

    /**
     * Gets the number of currently allocated (active or draining) connections.
     *
     * @returns The number of allocated connections.
     */
    uint16_t GetActiveConnectionCount(void) const { return mExternalConnectionCount + mInternalConnectionCount; }

    /**
     * Gets the number of currently allocated (active or stopping) servers.
     *
     * @returns The number of allocated servers.
     */
    uint16_t GetActiveServerCount(void) const
    {
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
        return mActiveServerCount;
#else
        return 0;
#endif
    }

private:
    static bool IsValidNetif(NetifIdentifier aNetif);
#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    static DisconnectReason MapPlatDisconnectReason(PlatTcp::DisconnectReason aReason);
    uint32_t                ResolveIfIndex(NetifIdentifier aNetif) const;
#endif

    Backend     SelectBackend(NetifIdentifier aNetif) const;
    Error       Connect(const ConnectConfig &aConfig, Connection *&aConnection, bool aIsInternal);
    Connection *AllocateConnection(bool aIsInternal);
    void        FreeConnection(Connection &aConnection);
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    Error   Listen(const ServerConfig &aConfig, Server *&aServer, bool aIsInternal);
    Server *AllocateServer(void);
    void    FreeServer(Server &aServer);
#endif
    void PostTasklet(void) { mTasklet.Post(); }
    void HandleTasklet(void);

    using ServiceTask = TaskletIn<TcpService, &TcpService::HandleTasklet>;

    Pool<Connection, kMaxConnections> mConnectionPool;
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    Pool<Server, kMaxServers> mServerPool;
#endif
    LinkedList<Connection> mActiveConnections;
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    LinkedList<Server> mActiveServers;
#endif
    ServiceTask mTasklet;
    uint16_t    mExternalConnectionCount;
    uint16_t    mInternalConnectionCount;
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    uint16_t mActiveServerCount;
#endif
};

/**
 * @}
 */

} // namespace Ip6
} // namespace ot

#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE

#endif // OT_CORE_NET_TCP6_SERVICE_HPP_
