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
 *   This file includes definitions for the network RCP QUIC transport.
 *
 *   QUIC v1 with TLS 1.3 and ALPN `spinel`, served with ngtcp2 and OpenSSL (3.5 or later). Both ends present a
 *   certificate; the host accepts exactly the client certificate whose DER has the configured SHA-256
 * (`quic-peer-pin`), so self-signed certificates work without a CA. The bridge opens one bidirectional stream and each
 * Spinel frame travels on it as `length (u16, big-endian) | frame`, in both directions. Liveness is QUIC's own: the
 * idle timeout and keep-alive PINGs at half of it. A connection whose handshake completes replaces the previous one.
 */

#ifndef OT_POSIX_PLATFORM_NET_RCP_QUIC_TRANSPORT_HPP_
#define OT_POSIX_PLATFORM_NET_RCP_QUIC_TRANSPORT_HPP_

#include "openthread-posix-config.h"

#if OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE

#include <stdint.h>

#include <ngtcp2/ngtcp2.h>
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_ossl.h>
#include <openssl/ssl.h>

#include "net_rcp_framing.hpp"
#include "net_rcp_transport.hpp"
#include "lib/url/url.hpp"

namespace ot {
namespace Posix {
namespace NetRcp {

/**
 * The QUIC transport.
 */
class QuicTransport : public Transport
{
public:
    static constexpr char     kAlpn[]         = "spinel"; ///< The ALPN protocol ID.
    static constexpr uint8_t  kPinSize        = 32;       ///< Size of a certificate pin (SHA-256).
    static constexpr uint8_t  kMaxConnections = 2;        ///< The live connection and one in its handshake.
    static constexpr uint32_t kSendBufferSize = 32768;    ///< Stream bytes held until acknowledged.
    static constexpr uint32_t kStreamWindow   = 65536;    ///< Receive window per stream and connection.

    /**
     * Counters since `Init()`.
     */
    struct Counters
    {
        uint32_t mConnections;       ///< Handshakes completed.
        uint32_t mHandshakeFailures; ///< Handshakes that failed.
        uint32_t mBadCertificates;   ///< Handshakes failed on a client certificate that is missing or not pinned.
        uint32_t mIdleTimeouts;      ///< Connections ended by the idle timeout.
        uint32_t mClosed;            ///< Connections closed by the bridge or failed after the handshake.
        uint32_t mStreamErrors;      ///< Connections closed for a bad length prefix or a second stream.
        uint32_t mUnknownPackets;    ///< Packets for no connection.
        uint32_t mTxFull;            ///< Frames refused because the send buffer was full.
    };

    /**
     * Initializes the transport.
     *
     * @param[in] aCallbacks  The owner.
     */
    explicit QuicTransport(Callbacks &aCallbacks);

    /**
     * Loads the key material from the radio URL and clears the counters.
     *
     * Reads `quic-cert` and `quic-key` (the host's certificate and private key, PEM or DER) and `quic-peer-pin` (the
     * SHA-256 of the bridge certificate's DER, 64 hex digits).
     *
     * @param[in] aUrl            The radio URL.
     * @param[in] aIdleTimeoutUs  The idle timeout in microseconds.
     * @param[in] aInitialRttUs   The RTT assumed before the first sample, and again after persistent congestion, in
     *                            microseconds.
     *
     * @retval OT_ERROR_NONE          The transport is ready.
     * @retval OT_ERROR_INVALID_ARGS  A parameter is missing or its file cannot be used.
     * @retval OT_ERROR_FAILED        The TLS library could not be set up.
     */
    otError Init(const Url::Url &aUrl, uint64_t aIdleTimeoutUs, uint64_t aInitialRttUs);

    /**
     * Sets the local address of the owner's socket, used as the local end of every QUIC path.
     *
     * @param[in] aAddress  The bound address.
     */
    void SetLocalAddress(const SocketAddress &aAddress) { mLocal = aAddress; }

    void HandleDatagram(const uint8_t *aDatagram, size_t aLength, const SocketAddress &aPeer, uint64_t aNowUs) override;
    otError  SendFrame(const uint8_t *aFrame, uint16_t aLength, uint64_t aNowUs) override;
    uint64_t Process(uint64_t aNowUs) override;
    bool     IsConnected(void) const override { return mActive != nullptr; }
    void     Disconnect(uint64_t aNowUs) override;
    void     Deinit(void) override;

    /**
     * Returns the counters.
     *
     * @returns The counters.
     */
    const Counters &GetCounters(void) const { return mCounters; }

private:
    struct Connection
    {
        bool                    mInUse;
        bool                    mHandshakeDone;
        bool                    mBadCertificate;
        bool                    mStreamError;
        bool                    mStreamClosed;
        QuicTransport          *mOwner;
        ngtcp2_conn            *mConn;
        SSL                    *mSsl;
        ngtcp2_crypto_ossl_ctx *mOsslCtx;
        ngtcp2_crypto_conn_ref  mConnRef;
        ngtcp2_cid              mOriginalDcid;
        SocketAddress           mPeer;
        int64_t                 mStreamId;
        uint64_t                mAckedOffset;
        uint64_t                mSentOffset;
        uint64_t                mQueuedOffset;
        FrameReassembler        mReassembler;
        uint8_t                 mSendBuffer[kSendBufferSize];
    };

    enum CloseKind : uint8_t
    {
        kCloseSilently,
        kCloseApplication,
        kCloseLibraryError,
        kCloseTlsAlert,
    };

    Connection *FindConnection(const ngtcp2_version_cid &aCid, const SocketAddress &aPeer);
    Connection *Accept(const uint8_t *aDatagram, size_t aLength, const SocketAddress &aPeer, uint64_t aNowUs);
    void        Close(Connection &aConnection, CloseKind aKind, int aLibraryError, uint64_t aNowUs);
    void        Fail(Connection &aConnection, int aError, uint64_t aNowUs);
    void        WritePackets(Connection &aConnection, uint64_t aNowUs);
    void        SendVersionNegotiation(const ngtcp2_version_cid &aCid, const SocketAddress &aPeer);
    void        HandleHandshakeDone(Connection &aConnection, uint64_t aNowUs);
    otError     LoadKeys(const Url::Url &aUrl);

    static ngtcp2_conn *GetConn(ngtcp2_crypto_conn_ref *aConnRef);
    static int          HandleHandshakeCompleted(ngtcp2_conn *aConn, void *aUserData);
    static int          HandleStreamOpen(ngtcp2_conn *aConn, int64_t aStreamId, void *aUserData);
    static int          HandleRecvStreamData(ngtcp2_conn   *aConn,
                                             uint32_t       aFlags,
                                             int64_t        aStreamId,
                                             uint64_t       aOffset,
                                             const uint8_t *aData,
                                             size_t         aLength,
                                             void          *aUserData,
                                             void          *aStreamUserData);
    static int          HandleAckedStreamData(ngtcp2_conn *aConn,
                                              int64_t      aStreamId,
                                              uint64_t     aOffset,
                                              uint64_t     aLength,
                                              void        *aUserData,
                                              void        *aStreamUserData);
    static int          HandleStreamClose(ngtcp2_conn *aConn,
                                          uint32_t     aFlags,
                                          int64_t      aStreamId,
                                          uint64_t     aAppErrorCode,
                                          void        *aUserData,
                                          void        *aStreamUserData);
    static int          HandleGetNewConnectionId(ngtcp2_conn *aConn,
                                                 ngtcp2_cid  *aCid,
                                                 uint8_t     *aToken,
                                                 size_t       aCidLength,
                                                 void        *aUserData);
    static void         HandleRand(uint8_t *aDest, size_t aLength, const ngtcp2_rand_ctx *aRandCtx);
    static void         HandleFrameReceived(void *aContext, const uint8_t *aFrame, uint16_t aLength);
    static int          VerifyPeer(int aPreverifyOk, X509_STORE_CTX *aStoreCtx);
    static int          SelectAlpn(SSL                  *aSsl,
                                   const unsigned char **aOut,
                                   unsigned char        *aOutLength,
                                   const unsigned char  *aIn,
                                   unsigned int          aInLength,
                                   void                 *aArg);

    Callbacks    &mCallbacks;
    Counters      mCounters;
    uint64_t      mIdleTimeoutUs;
    uint64_t      mInitialRttUs;
    SSL_CTX      *mSslCtx;
    uint8_t       mPeerPin[kPinSize];
    SocketAddress mLocal;
    Connection   *mActive;
    uint64_t      mCallbackNowUs;
    Connection    mConnections[kMaxConnections];
};

} // namespace NetRcp
} // namespace Posix
} // namespace ot

#endif // OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
#endif // OT_POSIX_PLATFORM_NET_RCP_QUIC_TRANSPORT_HPP_
