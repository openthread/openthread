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
 *   This file implements the network RCP QUIC transport.
 */

#include "openthread-posix-config.h"

#include "net_rcp_quic_transport.hpp"

#if OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/x509.h>

#include "logger.hpp"
#include "platform-posix.h"
#include "common/code_utils.hpp"

namespace ot {
namespace Posix {
namespace NetRcp {

namespace {

class QuicLog : public Logger<QuicLog>
{
public:
    static const char kLogModuleName[];
};

const char QuicLog::kLogModuleName[] = "NetRcpQuic";

static constexpr size_t   kScidLength      = 18;
static constexpr size_t   kMaxPacketSize   = 1500;
static constexpr uint64_t kNsPerUs         = 1000;
static constexpr uint64_t kHandshakeNs     = 10ull * 1000 * 1000 * 1000;
static constexpr uint64_t kAppErrorNone    = 0;
static constexpr uint64_t kAppErrorReplace = 1;
static constexpr uint64_t kAppErrorFraming = 2;

ngtcp2_tstamp ToNs(uint64_t aUs) { return static_cast<ngtcp2_tstamp>(aUs * kNsPerUs); }

uint64_t ToUs(ngtcp2_tstamp aNs) { return (aNs == UINT64_MAX) ? UINT64_MAX : (aNs + kNsPerUs - 1) / kNsPerUs; }

bool ParseHex(const char *aHex, uint8_t *aOut, size_t aSize)
{
    bool ok = (aHex != nullptr) && (strlen(aHex) == aSize * 2);

    for (size_t i = 0; ok && i < aSize; i++)
    {
        unsigned int value;

        ok      = isxdigit(static_cast<unsigned char>(aHex[i * 2])) &&
                  isxdigit(static_cast<unsigned char>(aHex[i * 2 + 1])) && (sscanf(&aHex[i * 2], "%2x", &value) == 1);
        aOut[i] = static_cast<uint8_t>(value);
    }

    return ok;
}

ngtcp2_path MakePath(const SocketAddress &aLocal, const SocketAddress &aRemote)
{
    ngtcp2_path path;

    memset(&path, 0, sizeof(path));
    path.local.addr     = const_cast<sockaddr *>(reinterpret_cast<const sockaddr *>(&aLocal.mAddress));
    path.local.addrlen  = aLocal.mLength;
    path.remote.addr    = const_cast<sockaddr *>(reinterpret_cast<const sockaddr *>(&aRemote.mAddress));
    path.remote.addrlen = aRemote.mLength;

    return path;
}

} // namespace

constexpr char QuicTransport::kAlpn[];

QuicTransport::QuicTransport(Callbacks &aCallbacks)
    : mCallbacks(aCallbacks)
    , mIdleTimeoutUs(0)
    , mInitialRttUs(0)
    , mSslCtx(nullptr)
    , mActive(nullptr)
    , mCallbackNowUs(0)
{
    memset(&mCounters, 0, sizeof(mCounters));
    memset(mPeerPin, 0, sizeof(mPeerPin));
    memset(&mLocal, 0, sizeof(mLocal));

    for (Connection &connection : mConnections)
    {
        connection.mInUse = false;
    }
}

//---------------------------------------------------------------------------------------------------------------------
// Setup

otError QuicTransport::LoadKeys(const Url::Url &aUrl)
{
    otError     error = OT_ERROR_NONE;
    const char *cert  = aUrl.GetValue("quic-cert");
    const char *key   = aUrl.GetValue("quic-key");
    const char *pin   = aUrl.GetValue("quic-peer-pin");

    if (cert == nullptr || key == nullptr || pin == nullptr)
    {
        QuicLog::LogCrit("spinel+quic needs quic-cert, quic-key and quic-peer-pin");
        ExitNow(error = OT_ERROR_INVALID_ARGS);
    }

    if (strcmp(pin, "any") == 0)
    {
        // No client certificate is requested, so any bridge that reaches the port can take the radio.
        QuicLog::LogWarn("quic-peer-pin=any: accepting any bridge without authenticating it");
        SSL_CTX_set_verify(mSslCtx, SSL_VERIFY_NONE, nullptr);
    }
    else if (!ParseHex(pin, mPeerPin, sizeof(mPeerPin)))
    {
        QuicLog::LogCrit("quic-peer-pin must be the SHA-256 of the bridge certificate, 64 hex digits, or 'any'");
        ExitNow(error = OT_ERROR_INVALID_ARGS);
    }

    if (SSL_CTX_use_certificate_chain_file(mSslCtx, cert) != 1 &&
        SSL_CTX_use_certificate_file(mSslCtx, cert, SSL_FILETYPE_ASN1) != 1)
    {
        QuicLog::LogCrit("Cannot load quic-cert '%s'", cert);
        ExitNow(error = OT_ERROR_INVALID_ARGS);
    }

    if (SSL_CTX_use_PrivateKey_file(mSslCtx, key, SSL_FILETYPE_PEM) != 1 &&
        SSL_CTX_use_PrivateKey_file(mSslCtx, key, SSL_FILETYPE_ASN1) != 1)
    {
        QuicLog::LogCrit("Cannot load quic-key '%s'", key);
        ExitNow(error = OT_ERROR_INVALID_ARGS);
    }

    if (SSL_CTX_check_private_key(mSslCtx) != 1)
    {
        QuicLog::LogCrit("quic-key does not match quic-cert");
        ExitNow(error = OT_ERROR_INVALID_ARGS);
    }

exit:
    return error;
}

otError QuicTransport::Init(const Url::Url &aUrl, uint64_t aIdleTimeoutUs, uint64_t aInitialRttUs)
{
    otError error = OT_ERROR_NONE;

    Deinit();
    memset(&mCounters, 0, sizeof(mCounters));
    mIdleTimeoutUs = aIdleTimeoutUs;
    mInitialRttUs  = aInitialRttUs;

    // The radio interface lives in a static object that is destroyed after `atexit()` handlers have run, so keep
    // OpenSSL from cleaning itself up at exit before the connections are freed.
    VerifyOrExit(OPENSSL_init_ssl(OPENSSL_INIT_NO_ATEXIT, nullptr) == 1, error = OT_ERROR_FAILED);
    VerifyOrExit(ngtcp2_crypto_ossl_init() == 0, error = OT_ERROR_FAILED);

    mSslCtx = SSL_CTX_new(TLS_server_method());
    VerifyOrExit(mSslCtx != nullptr, error = OT_ERROR_FAILED);
    VerifyOrExit(SSL_CTX_set_min_proto_version(mSslCtx, TLS1_3_VERSION) == 1, error = OT_ERROR_FAILED);
    VerifyOrExit(SSL_CTX_set_max_proto_version(mSslCtx, TLS1_3_VERSION) == 1, error = OT_ERROR_FAILED);
    SSL_CTX_set_num_tickets(mSslCtx, 0);
    SSL_CTX_set_app_data(mSslCtx, this);
    SSL_CTX_set_verify(mSslCtx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, VerifyPeer);
    SSL_CTX_set_alpn_select_cb(mSslCtx, SelectAlpn, nullptr);

    SuccessOrExit(error = LoadKeys(aUrl));

exit:
    if (error != OT_ERROR_NONE)
    {
        Deinit();
    }

    return error;
}

void QuicTransport::Disconnect(uint64_t aNowUs)
{
    VerifyOrExit(mActive != nullptr);

    QuicLog::LogNote("Closing the connection");
    Close(*mActive, kCloseApplication, static_cast<int>(kAppErrorNone), aNowUs);

exit:
    return;
}

void QuicTransport::Deinit(void)
{
    // ngtcp2 requires time never to go backwards, so closing uses the current time, not the last one seen.
    uint64_t now = MonotonicNowUs();

    for (Connection &connection : mConnections)
    {
        if (connection.mInUse)
        {
            Close(connection, kCloseApplication, 0, now);
        }
    }

    mActive = nullptr;

    if (mSslCtx != nullptr)
    {
        SSL_CTX_free(mSslCtx);
        mSslCtx = nullptr;
    }
}

//---------------------------------------------------------------------------------------------------------------------
// TLS callbacks

int QuicTransport::SelectAlpn(SSL                  *aSsl,
                              const unsigned char **aOut,
                              unsigned char        *aOutLength,
                              const unsigned char  *aIn,
                              unsigned int          aInLength,
                              void                 *aArg)
{
    int          result = SSL_TLSEXT_ERR_ALERT_FATAL;
    unsigned int i      = 0;

    OT_UNUSED_VARIABLE(aSsl);
    OT_UNUSED_VARIABLE(aArg);

    while (i < aInLength)
    {
        unsigned int length = aIn[i];

        if (i + 1 + length > aInLength)
        {
            break;
        }

        if (length == sizeof(kAlpn) - 1 && memcmp(&aIn[i + 1], kAlpn, length) == 0)
        {
            *aOut       = &aIn[i + 1];
            *aOutLength = static_cast<unsigned char>(length);
            result      = SSL_TLSEXT_ERR_OK;
            break;
        }

        i += 1 + length;
    }

    return result;
}

int QuicTransport::VerifyPeer(int aPreverifyOk, X509_STORE_CTX *aStoreCtx)
{
    int                     ok = 0;
    SSL                    *ssl;
    QuicTransport          *transport;
    ngtcp2_crypto_conn_ref *connRef;
    X509                   *cert;
    unsigned char          *der = nullptr;
    int                     derLength;
    uint8_t                 digest[EVP_MAX_MD_SIZE];
    unsigned int            digestLength = 0;

    OT_UNUSED_VARIABLE(aPreverifyOk);

    // Only the leaf matters: it is pinned, so the chain (normally a single self-signed certificate) is not checked.
    if (X509_STORE_CTX_get_error_depth(aStoreCtx) != 0)
    {
        ExitNow(ok = 1);
    }

    ssl       = static_cast<SSL *>(X509_STORE_CTX_get_ex_data(aStoreCtx, SSL_get_ex_data_X509_STORE_CTX_idx()));
    transport = static_cast<QuicTransport *>(SSL_CTX_get_app_data(SSL_get_SSL_CTX(ssl)));
    cert      = X509_STORE_CTX_get_current_cert(aStoreCtx);
    derLength = (cert != nullptr) ? i2d_X509(cert, &der) : -1;

    if (derLength > 0 &&
        EVP_Digest(der, static_cast<size_t>(derLength), digest, &digestLength, EVP_sha256(), nullptr) == 1 &&
        digestLength == kPinSize && memcmp(digest, transport->mPeerPin, kPinSize) == 0)
    {
        ok = 1;
    }
    else
    {
        connRef = static_cast<ngtcp2_crypto_conn_ref *>(SSL_get_app_data(ssl));
        static_cast<Connection *>(connRef->user_data)->mBadCertificate = true;
        X509_STORE_CTX_set_error(aStoreCtx, X509_V_ERR_CERT_REJECTED);
    }

exit:
    OPENSSL_free(der);
    return ok;
}

//---------------------------------------------------------------------------------------------------------------------
// ngtcp2 callbacks

ngtcp2_conn *QuicTransport::GetConn(ngtcp2_crypto_conn_ref *aConnRef)
{
    return static_cast<Connection *>(aConnRef->user_data)->mConn;
}

void QuicTransport::HandleRand(uint8_t *aDest, size_t aLength, const ngtcp2_rand_ctx *aRandCtx)
{
    OT_UNUSED_VARIABLE(aRandCtx);
    VerifyOrDie(RAND_bytes(aDest, static_cast<int>(aLength)) == 1, OT_EXIT_FAILURE);
}

int QuicTransport::HandleGetNewConnectionId(ngtcp2_conn *aConn,
                                            ngtcp2_cid  *aCid,
                                            uint8_t     *aToken,
                                            size_t       aCidLength,
                                            void        *aUserData)
{
    int rval = 0;

    OT_UNUSED_VARIABLE(aConn);
    OT_UNUSED_VARIABLE(aUserData);

    if (RAND_bytes(aCid->data, static_cast<int>(aCidLength)) != 1 ||
        RAND_bytes(aToken, NGTCP2_STATELESS_RESET_TOKENLEN) != 1)
    {
        rval = NGTCP2_ERR_CALLBACK_FAILURE;
    }

    aCid->datalen = aCidLength;

    return rval;
}

int QuicTransport::HandleHandshakeCompleted(ngtcp2_conn *aConn, void *aUserData)
{
    OT_UNUSED_VARIABLE(aConn);

    // Acted upon once the packet has been processed, outside ngtcp2's callbacks.
    static_cast<Connection *>(aUserData)->mHandshakeDone = true;

    return 0;
}

int QuicTransport::HandleStreamOpen(ngtcp2_conn *aConn, int64_t aStreamId, void *aUserData)
{
    Connection *connection = static_cast<Connection *>(aUserData);

    OT_UNUSED_VARIABLE(aConn);

    // The transport parameters allow one bidirectional stream and no unidirectional ones; refuse anything else.
    if (connection->mStreamId != -1 || !ngtcp2_is_bidi_stream(aStreamId))
    {
        connection->mStreamError = true;
    }
    else
    {
        connection->mStreamId = aStreamId;
    }

    return 0;
}

void QuicTransport::HandleFrameReceived(void *aContext, const uint8_t *aFrame, uint16_t aLength)
{
    Connection *connection = static_cast<Connection *>(aContext);

    if (connection == connection->mOwner->mActive)
    {
        connection->mOwner->mCallbacks.HandleFrame(aFrame, aLength);
    }
}

int QuicTransport::HandleRecvStreamData(ngtcp2_conn   *aConn,
                                        uint32_t       aFlags,
                                        int64_t        aStreamId,
                                        uint64_t       aOffset,
                                        const uint8_t *aData,
                                        size_t         aLength,
                                        void          *aUserData,
                                        void          *aStreamUserData)
{
    Connection *connection = static_cast<Connection *>(aUserData);

    OT_UNUSED_VARIABLE(aOffset);
    OT_UNUSED_VARIABLE(aStreamUserData);

    if (aStreamId != connection->mStreamId)
    {
        connection->mStreamError = true;
        ExitNow();
    }

    // A frame may arrive before the handshake has been acted upon; it is the active connection's by then.
    if (connection->mHandshakeDone && connection != connection->mOwner->mActive)
    {
        connection->mOwner->HandleHandshakeDone(*connection, connection->mOwner->mCallbackNowUs);
    }

    if (connection->mReassembler.Feed(aData, aLength, HandleFrameReceived, connection) != OT_ERROR_NONE)
    {
        connection->mStreamError = true;
        ExitNow();
    }

    if (aFlags & NGTCP2_STREAM_DATA_FLAG_FIN)
    {
        connection->mStreamClosed = true;
    }

    ngtcp2_conn_extend_max_stream_offset(aConn, aStreamId, aLength);
    ngtcp2_conn_extend_max_offset(aConn, aLength);

exit:
    return 0;
}

int QuicTransport::HandleAckedStreamData(ngtcp2_conn *aConn,
                                         int64_t      aStreamId,
                                         uint64_t     aOffset,
                                         uint64_t     aLength,
                                         void        *aUserData,
                                         void        *aStreamUserData)
{
    Connection *connection = static_cast<Connection *>(aUserData);

    OT_UNUSED_VARIABLE(aConn);
    OT_UNUSED_VARIABLE(aStreamId);
    OT_UNUSED_VARIABLE(aStreamUserData);

    if (aOffset + aLength > connection->mAckedOffset)
    {
        connection->mAckedOffset = aOffset + aLength;
    }

    return 0;
}

int QuicTransport::HandleStreamClose(ngtcp2_conn *aConn,
                                     uint32_t     aFlags,
                                     int64_t      aStreamId,
                                     uint64_t     aAppErrorCode,
                                     void        *aUserData,
                                     void        *aStreamUserData)
{
    Connection *connection = static_cast<Connection *>(aUserData);

    OT_UNUSED_VARIABLE(aConn);
    OT_UNUSED_VARIABLE(aFlags);
    OT_UNUSED_VARIABLE(aAppErrorCode);
    OT_UNUSED_VARIABLE(aStreamUserData);

    if (aStreamId == connection->mStreamId)
    {
        connection->mStreamClosed = true;
    }

    return 0;
}

//---------------------------------------------------------------------------------------------------------------------
// Connections

QuicTransport::Connection *QuicTransport::FindConnection(const ngtcp2_version_cid &aCid, const SocketAddress &aPeer)
{
    Connection *found = nullptr;

    for (Connection &connection : mConnections)
    {
        ngtcp2_cid scids[16];
        size_t     count;

        if (!connection.mInUse)
        {
            continue;
        }

        // Before the handshake the client still addresses the connection by the ID it chose itself.
        if (!connection.mHandshakeDone && connection.mPeer.Equals(aPeer) &&
            aCid.dcidlen == connection.mOriginalDcid.datalen &&
            memcmp(aCid.dcid, connection.mOriginalDcid.data, aCid.dcidlen) == 0)
        {
            found = &connection;
            break;
        }

        count = ngtcp2_conn_get_scid(connection.mConn, nullptr);

        if (count > OT_ARRAY_LENGTH(scids))
        {
            count = OT_ARRAY_LENGTH(scids);
        }

        count = ngtcp2_conn_get_scid(connection.mConn, scids);

        for (size_t i = 0; i < count; i++)
        {
            if (scids[i].datalen == aCid.dcidlen && memcmp(scids[i].data, aCid.dcid, aCid.dcidlen) == 0)
            {
                found = &connection;
                break;
            }
        }

        if (found != nullptr)
        {
            break;
        }
    }

    return found;
}

QuicTransport::Connection *QuicTransport::Accept(const uint8_t       *aDatagram,
                                                 size_t               aLength,
                                                 const SocketAddress &aPeer,
                                                 uint64_t             aNowUs)
{
    Connection             *connection = nullptr;
    ngtcp2_pkt_hd           header;
    ngtcp2_callbacks        callbacks;
    ngtcp2_settings         settings;
    ngtcp2_transport_params params;
    ngtcp2_cid              scid;
    ngtcp2_path             path;
    bool                    created = false;

    if (ngtcp2_accept(&header, aDatagram, aLength) != 0)
    {
        mCounters.mUnknownPackets++;
        ExitNow();
    }

    // A free slot, or else the one still in its handshake (never the live connection).
    for (Connection &candidate : mConnections)
    {
        if (!candidate.mInUse)
        {
            connection = &candidate;
            break;
        }
    }

    if (connection == nullptr)
    {
        for (Connection &candidate : mConnections)
        {
            if (&candidate != mActive)
            {
                Close(candidate, kCloseApplication, 0, aNowUs);
                connection = &candidate;
                break;
            }
        }
    }

    if (connection == nullptr)
    {
        ExitNow();
    }

    connection->mInUse          = true;
    connection->mHandshakeDone  = false;
    connection->mBadCertificate = false;
    connection->mStreamError    = false;
    connection->mStreamClosed   = false;
    connection->mOwner          = this;
    connection->mConn           = nullptr;
    connection->mSsl            = nullptr;
    connection->mOsslCtx        = nullptr;
    connection->mOriginalDcid   = header.dcid;
    connection->mPeer           = aPeer;
    connection->mStreamId       = -1;
    connection->mAckedOffset    = 0;
    connection->mSentOffset     = 0;
    connection->mQueuedOffset   = 0;
    connection->mReassembler.Reset();
    connection->mConnRef.get_conn  = GetConn;
    connection->mConnRef.user_data = connection;

    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.recv_client_initial      = ngtcp2_crypto_recv_client_initial_cb;
    callbacks.recv_crypto_data         = ngtcp2_crypto_recv_crypto_data_cb;
    callbacks.encrypt                  = ngtcp2_crypto_encrypt_cb;
    callbacks.decrypt                  = ngtcp2_crypto_decrypt_cb;
    callbacks.hp_mask                  = ngtcp2_crypto_hp_mask_cb;
    callbacks.update_key               = ngtcp2_crypto_update_key_cb;
    callbacks.delete_crypto_aead_ctx   = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
    callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;
    callbacks.get_path_challenge_data  = ngtcp2_crypto_get_path_challenge_data_cb;
    callbacks.version_negotiation      = ngtcp2_crypto_version_negotiation_cb;
    callbacks.rand                     = HandleRand;
    callbacks.get_new_connection_id    = HandleGetNewConnectionId;
    callbacks.handshake_completed      = HandleHandshakeCompleted;
    callbacks.stream_open              = HandleStreamOpen;
    callbacks.recv_stream_data         = HandleRecvStreamData;
    callbacks.acked_stream_data_offset = HandleAckedStreamData;
    callbacks.stream_close             = HandleStreamClose;

    ngtcp2_settings_default(&settings);
    settings.initial_ts        = ToNs(aNowUs);
    settings.handshake_timeout = kHandshakeNs;
    settings.initial_rtt       = ToNs(mInitialRttUs);
    // TODO: Each probe lost in a burst of loss doubles the probe timeout (RFC 9002 section 6.2.1), so five or six
    // lost in a row stall the stream for one to two seconds even with a low initial RTT. ngtcp2 has no setting to
    // cap this backoff.

    ngtcp2_transport_params_default(&params);
    params.initial_max_streams_bidi            = 1;
    params.initial_max_streams_uni             = 0;
    params.initial_max_stream_data_bidi_remote = kStreamWindow;
    params.initial_max_data                    = kStreamWindow;
    params.max_idle_timeout                    = ToNs(mIdleTimeoutUs);
    params.max_udp_payload_size                = kMaxDatagramLength;
    params.original_dcid                       = header.dcid;
    params.original_dcid_present               = 1;

    scid.datalen = kScidLength;
    VerifyOrExit(RAND_bytes(scid.data, kScidLength) == 1);

    path = MakePath(mLocal, aPeer);

    if (ngtcp2_conn_server_new(&connection->mConn, &header.scid, &scid, &path, header.version, &callbacks, &settings,
                               &params, nullptr, connection) != 0)
    {
        connection->mConn = nullptr;
        ExitNow();
    }

    VerifyOrExit(ngtcp2_crypto_ossl_ctx_new(&connection->mOsslCtx, nullptr) == 0);
    connection->mSsl = SSL_new(mSslCtx);
    VerifyOrExit(connection->mSsl != nullptr);
    ngtcp2_crypto_ossl_ctx_set_ssl(connection->mOsslCtx, connection->mSsl);
    VerifyOrExit(ngtcp2_crypto_ossl_configure_server_session(connection->mSsl) == 0);
    SSL_set_app_data(connection->mSsl, &connection->mConnRef);
    SSL_set_accept_state(connection->mSsl);
    ngtcp2_conn_set_tls_native_handle(connection->mConn, connection->mOsslCtx);
    ngtcp2_conn_set_keep_alive_timeout(connection->mConn, ToNs(mIdleTimeoutUs / 2));
    created = true;

exit:
    if (!created && connection != nullptr)
    {
        Close(*connection, kCloseSilently, 0, aNowUs);
        connection = nullptr;
    }

    return connection;
}

void QuicTransport::Close(Connection &aConnection, CloseKind aKind, int aLibraryError, uint64_t aNowUs)
{
    bool wasActive = (&aConnection == mActive);

    VerifyOrExit(aConnection.mInUse);

    if (aKind != kCloseSilently && aConnection.mConn != nullptr && !ngtcp2_conn_in_closing_period(aConnection.mConn) &&
        !ngtcp2_conn_in_draining_period(aConnection.mConn))
    {
        ngtcp2_ccerr        ccerr;
        ngtcp2_path_storage ps;
        ngtcp2_pkt_info     pi;
        uint8_t             packet[kMaxPacketSize];
        ngtcp2_ssize        length;

        ngtcp2_ccerr_default(&ccerr);

        switch (aKind)
        {
        case kCloseLibraryError:
            ngtcp2_ccerr_set_liberr(&ccerr, aLibraryError, nullptr, 0);
            break;
        case kCloseTlsAlert:
            ngtcp2_ccerr_set_tls_alert(&ccerr, ngtcp2_conn_get_tls_alert(aConnection.mConn), nullptr, 0);
            break;
        default:
            ngtcp2_ccerr_set_application_error(&ccerr, static_cast<uint64_t>(aLibraryError), nullptr, 0);
            break;
        }

        ngtcp2_path_storage_zero(&ps);
        length = ngtcp2_conn_write_connection_close(aConnection.mConn, &ps.path, &pi, packet, sizeof(packet), &ccerr,
                                                    ToNs(aNowUs));

        if (length > 0)
        {
            mCallbacks.SendDatagram(packet, static_cast<size_t>(length), aConnection.mPeer);
        }
    }

    if (aConnection.mConn != nullptr)
    {
        ngtcp2_conn_del(aConnection.mConn);
        aConnection.mConn = nullptr;
    }

    if (aConnection.mSsl != nullptr)
    {
        SSL_set_app_data(aConnection.mSsl, nullptr);
        SSL_free(aConnection.mSsl);
        aConnection.mSsl = nullptr;
    }

    if (aConnection.mOsslCtx != nullptr)
    {
        ngtcp2_crypto_ossl_ctx_del(aConnection.mOsslCtx);
        aConnection.mOsslCtx = nullptr;
    }

    aConnection.mInUse = false;

    if (wasActive)
    {
        mActive = nullptr;
    }

exit:
    return;
}

void QuicTransport::Fail(Connection &aConnection, int aError, uint64_t aNowUs)
{
    bool wasActive = (&aConnection == mActive);

    if (!aConnection.mHandshakeDone)
    {
        mCounters.mHandshakeFailures++;

        if (aConnection.mBadCertificate)
        {
            mCounters.mBadCertificates++;
            QuicLog::LogWarn("Handshake refused: the bridge's certificate is not the pinned one");
        }
        else
        {
            QuicLog::LogWarn("Handshake failed: %s", ngtcp2_strerror(aError));
        }
    }
    else if (aError == NGTCP2_ERR_IDLE_CLOSE)
    {
        mCounters.mIdleTimeouts++;
        QuicLog::LogNote("Connection idle, closed");
    }
    else
    {
        mCounters.mClosed++;
        QuicLog::LogNote("Connection closed: %s", ngtcp2_strerror(aError));
    }

    if (aError == NGTCP2_ERR_IDLE_CLOSE || aError == NGTCP2_ERR_DRAINING || aError == NGTCP2_ERR_CLOSING ||
        aError == NGTCP2_ERR_DROP_CONN)
    {
        Close(aConnection, kCloseSilently, 0, aNowUs);
    }
    else if (aError == NGTCP2_ERR_CRYPTO)
    {
        Close(aConnection, kCloseTlsAlert, 0, aNowUs);
    }
    else
    {
        Close(aConnection, kCloseLibraryError, aError, aNowUs);
    }

    if (wasActive)
    {
        mCallbacks.HandleConnectionDown();
    }
}

void QuicTransport::HandleHandshakeDone(Connection &aConnection, uint64_t aNowUs)
{
    char address[64];

    VerifyOrExit(&aConnection != mActive);

    if (mActive != nullptr)
    {
        QuicLog::LogNote("A new connection replaces the live one");
        Close(*mActive, kCloseApplication, static_cast<int>(kAppErrorReplace), aNowUs);
    }

    mActive = &aConnection;
    mCounters.mConnections++;
    QuicLog::LogNote("Connection from %s", aConnection.mPeer.ToString(address, sizeof(address)));
    mCallbacks.HandleConnectionUp(aConnection.mPeer);

exit:
    return;
}

void QuicTransport::WritePackets(Connection &aConnection, uint64_t aNowUs)
{
    ngtcp2_tstamp now = ToNs(aNowUs);

    while (aConnection.mInUse)
    {
        ngtcp2_path_storage ps;
        ngtcp2_pkt_info     pi;
        ngtcp2_vec          vec[2];
        size_t              vecCount = 0;
        int64_t             streamId = -1;
        ngtcp2_ssize        written  = -1;
        ngtcp2_ssize        length;
        uint8_t             packet[kMaxPacketSize];
        size_t              packetSize;
        SocketAddress       destination;

        if (aConnection.mStreamId != -1 && aConnection.mSentOffset < aConnection.mQueuedOffset)
        {
            uint64_t pending = aConnection.mQueuedOffset - aConnection.mSentOffset;
            uint32_t start   = static_cast<uint32_t>(aConnection.mSentOffset % kSendBufferSize);
            uint32_t first   = kSendBufferSize - start;

            streamId    = aConnection.mStreamId;
            vec[0].base = &aConnection.mSendBuffer[start];
            vec[0].len  = (pending < first) ? pending : first;
            vecCount    = 1;

            if (pending > first)
            {
                vec[1].base = aConnection.mSendBuffer;
                vec[1].len  = pending - first;
                vecCount    = 2;
            }
        }

        packetSize = ngtcp2_conn_get_path_max_tx_udp_payload_size(aConnection.mConn);

        if (packetSize > sizeof(packet))
        {
            packetSize = sizeof(packet);
        }

        ngtcp2_path_storage_zero(&ps);
        length = ngtcp2_conn_writev_stream(aConnection.mConn, &ps.path, &pi, packet, packetSize, &written,
                                           NGTCP2_WRITE_STREAM_FLAG_MORE, streamId, vec, vecCount, now);

        if (written > 0)
        {
            aConnection.mSentOffset += static_cast<uint64_t>(written);
        }

        if (length == NGTCP2_ERR_WRITE_MORE)
        {
            continue;
        }

        if (length == NGTCP2_ERR_STREAM_DATA_BLOCKED || length == NGTCP2_ERR_STREAM_SHUT_WR ||
            length == NGTCP2_ERR_STREAM_NOT_FOUND)
        {
            // Nothing more fits on the stream for now; send whatever else is due without stream data.
            ngtcp2_path_storage_zero(&ps);
            length = ngtcp2_conn_writev_stream(aConnection.mConn, &ps.path, &pi, packet, packetSize, nullptr,
                                               NGTCP2_WRITE_STREAM_FLAG_NONE, -1, nullptr, 0, now);
        }

        if (length < 0)
        {
            Fail(aConnection, static_cast<int>(length), aNowUs);
            break;
        }

        if (length == 0)
        {
            break;
        }

        memcpy(&destination.mAddress, ps.path.remote.addr, ps.path.remote.addrlen);
        destination.mLength = ps.path.remote.addrlen;
        mCallbacks.SendDatagram(packet, static_cast<size_t>(length), destination);
    }

    if (aConnection.mInUse)
    {
        ngtcp2_conn_update_pkt_tx_time(aConnection.mConn, now);
    }
}

void QuicTransport::SendVersionNegotiation(const ngtcp2_version_cid &aCid, const SocketAddress &aPeer)
{
    uint8_t        packet[kMaxPacketSize];
    uint8_t        unused;
    const uint32_t versions[] = {NGTCP2_PROTO_VER_V1};
    ngtcp2_ssize   length;

    VerifyOrExit(RAND_bytes(&unused, 1) == 1);
    length = ngtcp2_pkt_write_version_negotiation(packet, sizeof(packet), unused, aCid.scid, aCid.scidlen, aCid.dcid,
                                                  aCid.dcidlen, versions, OT_ARRAY_LENGTH(versions));

    if (length > 0)
    {
        mCallbacks.SendDatagram(packet, static_cast<size_t>(length), aPeer);
    }

exit:
    return;
}

//---------------------------------------------------------------------------------------------------------------------
// Transport

void QuicTransport::HandleDatagram(const uint8_t       *aDatagram,
                                   size_t               aLength,
                                   const SocketAddress &aPeer,
                                   uint64_t             aNowUs)
{
    ngtcp2_version_cid cid;
    Connection        *connection;
    ngtcp2_path        path;
    ngtcp2_pkt_info    pi;
    int                rval;

    VerifyOrExit(mSslCtx != nullptr);

    rval = ngtcp2_pkt_decode_version_cid(&cid, aDatagram, aLength, kScidLength);

    if (rval == NGTCP2_ERR_VERSION_NEGOTIATION)
    {
        SendVersionNegotiation(cid, aPeer);
        ExitNow();
    }

    if (rval != 0)
    {
        mCounters.mUnknownPackets++;
        ExitNow();
    }

    connection = FindConnection(cid, aPeer);

    if (connection == nullptr)
    {
        connection = Accept(aDatagram, aLength, aPeer, aNowUs);
        VerifyOrExit(connection != nullptr);
    }

    memset(&pi, 0, sizeof(pi));
    path           = MakePath(mLocal, aPeer);
    mCallbackNowUs = aNowUs;
    rval           = ngtcp2_conn_read_pkt(connection->mConn, &path, &pi, aDatagram, aLength, ToNs(aNowUs));

    if (rval != 0)
    {
        Fail(*connection, rval, aNowUs);
        ExitNow();
    }

    if (connection->mHandshakeDone)
    {
        HandleHandshakeDone(*connection, aNowUs);
    }

    if (connection->mStreamError || connection->mStreamClosed)
    {
        bool wasActive = (connection == mActive);

        if (connection->mStreamError)
        {
            mCounters.mStreamErrors++;
            QuicLog::LogWarn("Bad stream from the bridge; connection closed");
        }
        else
        {
            mCounters.mClosed++;
            QuicLog::LogNote("The bridge closed its stream; connection closed");
        }

        Close(*connection, kCloseApplication,
              static_cast<int>(connection->mStreamError ? kAppErrorFraming : kAppErrorNone), aNowUs);

        if (wasActive)
        {
            mCallbacks.HandleConnectionDown();
        }

        ExitNow();
    }

    WritePackets(*connection, aNowUs);

exit:
    return;
}

otError QuicTransport::SendFrame(const uint8_t *aFrame, uint16_t aLength, uint64_t aNowUs)
{
    otError     error      = OT_ERROR_NONE;
    Connection *connection = mActive;
    uint8_t     prefix[kLengthFieldSize];

    VerifyOrExit(aLength > 0 && aLength <= kMaxFrameLength, error = OT_ERROR_INVALID_ARGS);
    VerifyOrExit(connection != nullptr, error = OT_ERROR_INVALID_STATE);

    if (connection->mQueuedOffset - connection->mAckedOffset + kLengthFieldSize + aLength > kSendBufferSize)
    {
        mCounters.mTxFull++;
        ExitNow(error = OT_ERROR_NO_BUFS);
    }

    IgnoreError(EncodeFramePrefix(aLength, prefix));

    for (uint32_t i = 0; i < static_cast<uint32_t>(kLengthFieldSize + aLength); i++)
    {
        uint8_t byte = (i < kLengthFieldSize) ? prefix[i] : aFrame[i - kLengthFieldSize];

        connection->mSendBuffer[(connection->mQueuedOffset + i) % kSendBufferSize] = byte;
    }

    connection->mQueuedOffset += kLengthFieldSize + aLength;

    // The bridge opens the stream; until it has, frames wait in the buffer.
    WritePackets(*connection, aNowUs);

exit:
    return error;
}

uint64_t QuicTransport::Process(uint64_t aNowUs)
{
    uint64_t deadline = UINT64_MAX;

    for (Connection &connection : mConnections)
    {
        ngtcp2_tstamp expiry;
        int           rval;

        if (!connection.mInUse)
        {
            continue;
        }

        expiry = ngtcp2_conn_get_expiry(connection.mConn);

        if (expiry <= ToNs(aNowUs))
        {
            rval = ngtcp2_conn_handle_expiry(connection.mConn, ToNs(aNowUs));

            if (rval != 0)
            {
                Fail(connection, rval, aNowUs);
                continue;
            }

            WritePackets(connection, aNowUs);

            if (!connection.mInUse)
            {
                continue;
            }

            expiry = ngtcp2_conn_get_expiry(connection.mConn);
        }

        if (ToUs(expiry) < deadline)
        {
            deadline = ToUs(expiry);
        }
    }

    return deadline;
}

} // namespace NetRcp
} // namespace Posix
} // namespace ot

#endif // OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
