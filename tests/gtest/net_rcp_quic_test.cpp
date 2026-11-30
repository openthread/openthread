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
 *   Tests for the network RCP QUIC transport, over loopback UDP with an ngtcp2 + OpenSSL test client playing the
 *   radio bridge.
 */

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include <ngtcp2/ngtcp2.h>
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_ossl.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include "lib/url/url.hpp"
#include "posix/platform/net_rcp_framing.hpp"
#include "posix/platform/net_rcp_interface.hpp"

namespace ot {
namespace Posix {
namespace NetRcp {
namespace {

typedef std::vector<uint8_t> Bytes;

uint64_t NowNs(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);

    return static_cast<uint64_t>(now.tv_sec) * 1000000000ull + static_cast<uint64_t>(now.tv_nsec);
}

//---------------------------------------------------------------------------------------------------------------------
// Key material: self-signed P-256 certificates written as PEM, and their pins.

struct KeyPair
{
    std::string mCertPath;
    std::string mKeyPath;
    std::string mPin;
};

KeyPair MakeKeyPair(const std::string &aDir, const char *aName)
{
    KeyPair        pair;
    EVP_PKEY      *key  = EVP_EC_gen("P-256");
    X509          *cert = X509_new();
    X509_NAME     *name;
    FILE          *file;
    unsigned char *der = nullptr;
    int            derLength;
    uint8_t        digest[32];
    unsigned int   digestLength = 0;
    char           hex[65];

    X509_set_version(cert, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
    X509_gmtime_adj(X509_getm_notBefore(cert), -3600);
    X509_gmtime_adj(X509_getm_notAfter(cert), 3600);
    X509_set_pubkey(cert, key);
    name = X509_NAME_new();
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>(aName), -1, -1, 0);
    X509_set_subject_name(cert, name);
    X509_set_issuer_name(cert, name);
    X509_NAME_free(name);
    EXPECT_GT(X509_sign(cert, key, EVP_sha256()), 0);

    pair.mCertPath = aDir + "/" + aName + ".crt";
    pair.mKeyPath  = aDir + "/" + aName + ".key";
    file           = fopen(pair.mCertPath.c_str(), "w");
    PEM_write_X509(file, cert);
    fclose(file);
    file = fopen(pair.mKeyPath.c_str(), "w");
    PEM_write_PrivateKey(file, key, nullptr, nullptr, 0, nullptr, nullptr);
    fclose(file);

    derLength = i2d_X509(cert, &der);
    EVP_Digest(der, static_cast<size_t>(derLength), digest, &digestLength, EVP_sha256(), nullptr);

    for (unsigned int i = 0; i < digestLength; i++)
    {
        snprintf(&hex[i * 2], 3, "%02x", digest[i]);
    }

    pair.mPin = hex;

    OPENSSL_free(der);
    X509_free(cert);
    EVP_PKEY_free(key);

    return pair;
}

//---------------------------------------------------------------------------------------------------------------------
// The test client (the bridge's side).

class TestClient
{
public:
    TestClient(uint16_t aHostPort, const KeyPair &aKeys, const char *aAlpn)
        : mConn(nullptr)
        , mSsl(nullptr)
        , mSslCtx(nullptr)
        , mOsslCtx(nullptr)
        , mStreamId(-1)
        , mSentOffset(0)
        , mHandshakeDone(false)
        , mClosed(false)
    {
        ngtcp2_callbacks        callbacks;
        ngtcp2_settings         settings;
        ngtcp2_transport_params params;
        ngtcp2_cid              dcid;
        ngtcp2_cid              scid;
        ngtcp2_path             path;
        socklen_t               length = sizeof(mLocal);
        std::string             alpn   = std::string(1, static_cast<char>(strlen(aAlpn))) + aAlpn;

        mFd = socket(AF_INET, SOCK_DGRAM, 0);
        memset(&mLocal, 0, sizeof(mLocal));
        mLocal.sin_family      = AF_INET;
        mLocal.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(mFd, reinterpret_cast<sockaddr *>(&mLocal), sizeof(mLocal));
        getsockname(mFd, reinterpret_cast<sockaddr *>(&mLocal), &length);
        memset(&mRemote, 0, sizeof(mRemote));
        mRemote.sin_family      = AF_INET;
        mRemote.sin_port        = htons(aHostPort);
        mRemote.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        mSslCtx = SSL_CTX_new(TLS_client_method());
        SSL_CTX_set_min_proto_version(mSslCtx, TLS1_3_VERSION);
        SSL_CTX_use_certificate_file(mSslCtx, aKeys.mCertPath.c_str(), SSL_FILETYPE_PEM);
        SSL_CTX_use_PrivateKey_file(mSslCtx, aKeys.mKeyPath.c_str(), SSL_FILETYPE_PEM);
        SSL_CTX_set_verify(mSslCtx, SSL_VERIFY_NONE, nullptr);

        memset(&callbacks, 0, sizeof(callbacks));
        callbacks.client_initial           = ngtcp2_crypto_client_initial_cb;
        callbacks.recv_crypto_data         = ngtcp2_crypto_recv_crypto_data_cb;
        callbacks.encrypt                  = ngtcp2_crypto_encrypt_cb;
        callbacks.decrypt                  = ngtcp2_crypto_decrypt_cb;
        callbacks.hp_mask                  = ngtcp2_crypto_hp_mask_cb;
        callbacks.recv_retry               = ngtcp2_crypto_recv_retry_cb;
        callbacks.update_key               = ngtcp2_crypto_update_key_cb;
        callbacks.delete_crypto_aead_ctx   = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
        callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;
        callbacks.get_path_challenge_data  = ngtcp2_crypto_get_path_challenge_data_cb;
        callbacks.version_negotiation      = ngtcp2_crypto_version_negotiation_cb;
        callbacks.rand                     = Rand;
        callbacks.get_new_connection_id    = NewConnectionId;
        callbacks.handshake_completed      = HandshakeCompleted;
        callbacks.recv_stream_data         = RecvStreamData;

        ngtcp2_settings_default(&settings);
        settings.initial_ts = NowNs();

        ngtcp2_transport_params_default(&params);
        params.initial_max_streams_bidi           = 0;
        params.initial_max_stream_data_bidi_local = 65536;
        params.initial_max_data                   = 65536;
        params.max_idle_timeout                   = 30ull * 1000000000;

        dcid.datalen = 18;
        RAND_bytes(dcid.data, 18);
        scid.datalen = 18;
        RAND_bytes(scid.data, 18);

        path.local.addr     = reinterpret_cast<sockaddr *>(&mLocal);
        path.local.addrlen  = sizeof(mLocal);
        path.remote.addr    = reinterpret_cast<sockaddr *>(&mRemote);
        path.remote.addrlen = sizeof(mRemote);
        path.user_data      = nullptr;

        EXPECT_EQ(ngtcp2_conn_client_new(&mConn, &dcid, &scid, &path, NGTCP2_PROTO_VER_V1, &callbacks, &settings,
                                         &params, nullptr, this),
                  0);

        ngtcp2_crypto_ossl_ctx_new(&mOsslCtx, nullptr);
        mSsl = SSL_new(mSslCtx);
        ngtcp2_crypto_ossl_ctx_set_ssl(mOsslCtx, mSsl);
        ngtcp2_crypto_ossl_configure_client_session(mSsl);
        mConnRef.get_conn  = GetConn;
        mConnRef.user_data = this;
        SSL_set_app_data(mSsl, &mConnRef);
        SSL_set_connect_state(mSsl);
        SSL_set_alpn_protos(mSsl, reinterpret_cast<const unsigned char *>(alpn.data()),
                            static_cast<unsigned int>(alpn.size()));
        SSL_set_tlsext_host_name(mSsl, "otbr");
        ngtcp2_conn_set_tls_native_handle(mConn, mOsslCtx);
    }

    ~TestClient(void)
    {
        if (mConn != nullptr)
        {
            ngtcp2_conn_del(mConn);
        }

        SSL_set_app_data(mSsl, nullptr);
        SSL_free(mSsl);
        ngtcp2_crypto_ossl_ctx_del(mOsslCtx);
        SSL_CTX_free(mSslCtx);
        close(mFd);
    }

    bool OpenStream(void) { return ngtcp2_conn_open_bidi_stream(mConn, &mStreamId, nullptr) == 0; }

    void SendFrame(const Bytes &aFrame)
    {
        uint8_t prefix[kLengthFieldSize];

        ASSERT_EQ(EncodeFramePrefix(static_cast<uint16_t>(aFrame.size()), prefix), OT_ERROR_NONE);
        SendRaw(Bytes(prefix, prefix + sizeof(prefix)));
        SendRaw(aFrame);
    }

    // Stream bytes are kept for the whole test, so ngtcp2 can resend from them.
    void SendRaw(const Bytes &aBytes) { mStream.insert(mStream.end(), aBytes.begin(), aBytes.end()); }

    void Step(void)
    {
        uint8_t     buffer[2048];
        ssize_t     length;
        sockaddr_in from;
        socklen_t   fromLength;

        while (!mClosed)
        {
            ngtcp2_path     path;
            ngtcp2_pkt_info pi;
            int             rval;

            fromLength = sizeof(from);
            length =
                recvfrom(mFd, buffer, sizeof(buffer), MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&from), &fromLength);

            if (length <= 0)
            {
                break;
            }

            memset(&pi, 0, sizeof(pi));
            path.local.addr     = reinterpret_cast<sockaddr *>(&mLocal);
            path.local.addrlen  = sizeof(mLocal);
            path.remote.addr    = reinterpret_cast<sockaddr *>(&from);
            path.remote.addrlen = fromLength;
            path.user_data      = nullptr;
            rval                = ngtcp2_conn_read_pkt(mConn, &path, &pi, buffer, static_cast<size_t>(length), NowNs());

            if (rval != 0)
            {
                mClosed = true;
            }
        }

        if (!mClosed && ngtcp2_conn_get_expiry(mConn) <= NowNs() && ngtcp2_conn_handle_expiry(mConn, NowNs()) != 0)
        {
            mClosed = true;
        }

        Write();
    }

    bool     IsHandshakeDone(void) const { return mHandshakeDone; }
    uint64_t GetPeerMaxUdpPayloadSize(void) const
    {
        return ngtcp2_conn_get_remote_transport_params(mConn)->max_udp_payload_size;
    }
    bool                      IsClosed(void) const { return mClosed; }
    const std::vector<Bytes> &GetFrames(void) const { return mFrames; }

private:
    void Write(void)
    {
        uint8_t packet[1500];

        while (!mClosed)
        {
            ngtcp2_path_storage ps;
            ngtcp2_pkt_info     pi;
            ngtcp2_vec          vec;
            ngtcp2_ssize        written = -1;
            ngtcp2_ssize        length;
            int64_t             streamId = -1;
            size_t              count    = 0;

            if (mStreamId != -1 && mSentOffset < mStream.size())
            {
                vec.base = &mStream[mSentOffset];
                vec.len  = mStream.size() - mSentOffset;
                streamId = mStreamId;
                count    = 1;
            }

            ngtcp2_path_storage_zero(&ps);
            length = ngtcp2_conn_writev_stream(mConn, &ps.path, &pi, packet, sizeof(packet), &written,
                                               NGTCP2_WRITE_STREAM_FLAG_MORE, streamId, &vec, count, NowNs());

            if (written > 0)
            {
                mSentOffset += static_cast<size_t>(written);
            }

            if (length == NGTCP2_ERR_WRITE_MORE)
            {
                continue;
            }

            if (length <= 0)
            {
                break;
            }

            sendto(mFd, packet, static_cast<size_t>(length), 0, reinterpret_cast<sockaddr *>(&mRemote),
                   sizeof(mRemote));
        }

        if (!mClosed)
        {
            ngtcp2_conn_update_pkt_tx_time(mConn, NowNs());
        }
    }

    static ngtcp2_conn *GetConn(ngtcp2_crypto_conn_ref *aRef)
    {
        return static_cast<TestClient *>(aRef->user_data)->mConn;
    }

    static void Rand(uint8_t *aDest, size_t aLength, const ngtcp2_rand_ctx *)
    {
        RAND_bytes(aDest, static_cast<int>(aLength));
    }

    static int NewConnectionId(ngtcp2_conn *, ngtcp2_cid *aCid, uint8_t *aToken, size_t aLength, void *)
    {
        RAND_bytes(aCid->data, static_cast<int>(aLength));
        aCid->datalen = aLength;
        RAND_bytes(aToken, NGTCP2_STATELESS_RESET_TOKENLEN);
        return 0;
    }

    static int HandshakeCompleted(ngtcp2_conn *, void *aUserData)
    {
        static_cast<TestClient *>(aUserData)->mHandshakeDone = true;
        return 0;
    }

    static void CollectFrame(void *aContext, const uint8_t *aFrame, uint16_t aLength)
    {
        static_cast<TestClient *>(aContext)->mFrames.push_back(Bytes(aFrame, aFrame + aLength));
    }

    static int RecvStreamData(ngtcp2_conn *aConn,
                              uint32_t,
                              int64_t aStreamId,
                              uint64_t,
                              const uint8_t *aData,
                              size_t         aLength,
                              void          *aUserData,
                              void *)
    {
        TestClient *client = static_cast<TestClient *>(aUserData);

        EXPECT_EQ(client->mReassembler.Feed(aData, aLength, CollectFrame, client), OT_ERROR_NONE);
        ngtcp2_conn_extend_max_stream_offset(aConn, aStreamId, aLength);
        ngtcp2_conn_extend_max_offset(aConn, aLength);
        return 0;
    }

    int                     mFd;
    sockaddr_in             mLocal;
    sockaddr_in             mRemote;
    ngtcp2_conn            *mConn;
    SSL                    *mSsl;
    SSL_CTX                *mSslCtx;
    ngtcp2_crypto_ossl_ctx *mOsslCtx;
    ngtcp2_crypto_conn_ref  mConnRef;
    int64_t                 mStreamId;
    Bytes                   mStream;
    size_t                  mSentOffset;
    bool                    mHandshakeDone;
    bool                    mClosed;
    FrameReassembler        mReassembler;
    std::vector<Bytes>      mFrames;
};

//---------------------------------------------------------------------------------------------------------------------
// Fixture: a host interface on loopback with fresh keys.

struct ReceiveCounter
{
    int mCount = 0;
};

void CountFrame(void *aContext) { static_cast<ReceiveCounter *>(aContext)->mCount++; }

class PosixNetRcpQuic : public testing::Test
{
protected:
    static void SetUpTestSuite(void)
    {
        char dirTemplate[] = "/tmp/ot-net-rcp-quic-XXXXXX";

        ASSERT_EQ(ngtcp2_crypto_ossl_init(), 0);
        sDir    = mkdtemp(dirTemplate);
        sHost   = MakeKeyPair(sDir, "host");
        sBridge = MakeKeyPair(sDir, "bridge");
        sStray  = MakeKeyPair(sDir, "stray");
    }

    void Open(const char *aExtra, const char *aPin = nullptr)
    {
        snprintf(mUrlString, sizeof(mUrlString),
                 "spinel+quic://127.0.0.1:0?quic-cert=%s&quic-key=%s&quic-peer-pin=%s%s", sHost.mCertPath.c_str(),
                 sHost.mKeyPath.c_str(), (aPin != nullptr) ? aPin : sBridge.mPin.c_str(), aExtra);
        ASSERT_EQ(mUrl.Init(mUrlString), OT_ERROR_NONE);
        mInterface = new NetRcpInterface(mUrl);
        ASSERT_EQ(mInterface->Open(CountFrame, &mCounter, mRxBuffer), OT_ERROR_NONE);
    }

    void TearDown(void) override { delete mInterface; }

    // Runs the client(s) and the host until the condition holds or the time runs out.
    bool RunUntil(const std::function<bool(void)> &aCondition, std::vector<TestClient *> aClients, uint64_t aTimeoutMs)
    {
        uint64_t end = NowNs() + aTimeoutMs * 1000000;

        while (!aCondition() && NowNs() < end)
        {
            for (TestClient *client : aClients)
            {
                client->Step();
            }

            mInterface->WaitForFrame(1000);
        }

        return aCondition();
    }

    const QuicTransport::Counters &Counters(void) const { return mInterface->GetQuicTransport().GetCounters(); }

    static std::string sDir;
    static KeyPair     sHost;
    static KeyPair     sBridge;
    static KeyPair     sStray;

    char                                   mUrlString[1024];
    Url::Url                               mUrl;
    Spinel::SpinelInterface::RxFrameBuffer mRxBuffer;
    ReceiveCounter                         mCounter;
    NetRcpInterface                       *mInterface = nullptr;
};

std::string PosixNetRcpQuic::sDir;
KeyPair     PosixNetRcpQuic::sHost;
KeyPair     PosixNetRcpQuic::sBridge;
KeyPair     PosixNetRcpQuic::sStray;

TEST_F(PosixNetRcpQuic, NameMatch)
{
    EXPECT_TRUE(NetRcpInterface::IsInterfaceNameMatch("spinel+quic"));
    EXPECT_FALSE(NetRcpInterface::IsInterfaceNameMatch("spinel+quick"));
}

TEST_F(PosixNetRcpQuic, OpenRefusesMissingOrBadKeys)
{
    static const char *kUrls[] = {
        "spinel+quic://127.0.0.1:0",
        "spinel+quic://127.0.0.1:0?quic-cert=/nonexistent&quic-key=/nonexistent&quic-peer-pin="
        "0000000000000000000000000000000000000000000000000000000000000000",
    };

    for (const char *urlString : kUrls)
    {
        char     copy[512];
        Url::Url url;

        strcpy(copy, urlString);
        ASSERT_EQ(url.Init(copy), OT_ERROR_NONE);

        NetRcpInterface interface(url);
        EXPECT_EQ(interface.Open(CountFrame, &mCounter, mRxBuffer), OT_ERROR_INVALID_ARGS) << urlString;
    }

    // Too short, and the right length but not all hex digits (a sign or a space that sscanf alone would accept).
    static const char *kBadPins[] = {"abcd", "-f00000000000000000000000000000000000000000000000000000000000000",
                                     " f00000000000000000000000000000000000000000000000000000000000000"};

    for (const char *pin : kBadPins)
    {
        char     copy[1024];
        Url::Url url;

        snprintf(copy, sizeof(copy), "spinel+quic://127.0.0.1:0?quic-cert=%s&quic-key=%s&quic-peer-pin=%s",
                 sHost.mCertPath.c_str(), sHost.mKeyPath.c_str(), pin);
        ASSERT_EQ(url.Init(copy), OT_ERROR_NONE);

        NetRcpInterface interface(url);
        EXPECT_EQ(interface.Open(CountFrame, &mCounter, mRxBuffer), OT_ERROR_INVALID_ARGS) << pin;
    }
}

TEST_F(PosixNetRcpQuic, OpenRefusesBadInitialRtt)
{
    static const char *kValues[] = {"0", "10001", "x"};

    for (const char *value : kValues)
    {
        char     copy[1024];
        Url::Url url;

        snprintf(copy, sizeof(copy),
                 "spinel+quic://127.0.0.1:0?quic-cert=%s&quic-key=%s&quic-peer-pin=%s&quic-initial-rtt-ms=%s",
                 sHost.mCertPath.c_str(), sHost.mKeyPath.c_str(), sBridge.mPin.c_str(), value);
        ASSERT_EQ(url.Init(copy), OT_ERROR_NONE);

        NetRcpInterface interface(url);
        EXPECT_EQ(interface.Open(CountFrame, &mCounter, mRxBuffer), OT_ERROR_INVALID_ARGS) << value;
    }
}

TEST_F(PosixNetRcpQuic, InitialRttAcceptedAndConnects)
{
    Open("&quic-initial-rtt-ms=10");
    TestClient client(mInterface->GetBoundPort(), sBridge, "spinel");

    ASSERT_TRUE(RunUntil([&] { return mInterface->IsConnected(); }, {&client}, 2000));
    ASSERT_TRUE(client.OpenStream());
    client.SendFrame(Bytes{0x80, 0x06, 0x00, 0x01});
    ASSERT_TRUE(RunUntil([&] { return mCounter.mCount == 1; }, {&client}, 2000));
}

TEST_F(PosixNetRcpQuic, AdvertisesMaxDatagramLength)
{
    Open("");
    TestClient client(mInterface->GetBoundPort(), sBridge, "spinel");

    ASSERT_TRUE(RunUntil([&] { return client.IsHandshakeDone(); }, {&client}, 2000));
    EXPECT_EQ(client.GetPeerMaxUdpPayloadSize(), kMaxDatagramLength);
}

TEST_F(PosixNetRcpQuic, HandshakeThenFramesBothWays)
{
    Open("");
    TestClient client(mInterface->GetBoundPort(), sBridge, "spinel");

    ASSERT_TRUE(RunUntil([&] { return mInterface->IsConnected(); }, {&client}, 2000));
    EXPECT_EQ(Counters().mConnections, 1u);

    // A host frame sent before the bridge opened its stream waits for it.
    ASSERT_EQ(mInterface->SendFrame(reinterpret_cast<const uint8_t *>("\x80\x02\x01"), 3), OT_ERROR_NONE);

    ASSERT_TRUE(client.OpenStream());
    client.SendFrame(Bytes{0x80, 0x06, 0x00, 0x01});
    client.SendFrame(Bytes(kMaxFrameLength, 0x5A));

    ASSERT_TRUE(RunUntil([&] { return mCounter.mCount == 2 && client.GetFrames().size() == 1; }, {&client}, 2000));
    EXPECT_EQ(Bytes(mRxBuffer.GetFrame(), mRxBuffer.GetFrame() + mRxBuffer.GetLength()), Bytes(kMaxFrameLength, 0x5A));
    EXPECT_EQ(client.GetFrames()[0], (Bytes{0x80, 0x02, 0x01}));

    for (int i = 0; i < 50; i++)
    {
        uint8_t frame[2] = {0x81, static_cast<uint8_t>(i)};

        ASSERT_EQ(mInterface->SendFrame(frame, sizeof(frame)), OT_ERROR_NONE);
    }

    ASSERT_TRUE(RunUntil([&] { return client.GetFrames().size() == 51; }, {&client}, 2000));

    for (int i = 0; i < 50; i++)
    {
        EXPECT_EQ(client.GetFrames()[1 + i], (Bytes{0x81, static_cast<uint8_t>(i)}));
    }
}

TEST_F(PosixNetRcpQuic, UnpinnedClientCertificateIsRefused)
{
    Open("");
    TestClient client(mInterface->GetBoundPort(), sStray, "spinel");

    ASSERT_TRUE(RunUntil([&] { return Counters().mHandshakeFailures == 1; }, {&client}, 2000));
    EXPECT_EQ(Counters().mBadCertificates, 1u);
    EXPECT_FALSE(mInterface->IsConnected());
    EXPECT_TRUE(RunUntil([&] { return client.IsClosed(); }, {&client}, 2000));
}

TEST_F(PosixNetRcpQuic, AnyPinAcceptsUnpinnedClient)
{
    Open("", "any");
    TestClient client(mInterface->GetBoundPort(), sStray, "spinel");

    ASSERT_TRUE(RunUntil([&] { return mInterface->IsConnected(); }, {&client}, 2000));
    EXPECT_EQ(Counters().mBadCertificates, 0u);
    ASSERT_TRUE(client.OpenStream());
    client.SendFrame(Bytes{0x80, 0x06, 0x00, 0x01});
    ASSERT_TRUE(RunUntil([&] { return mCounter.mCount == 1; }, {&client}, 2000));
}

TEST_F(PosixNetRcpQuic, WrongAlpnIsRefused)
{
    Open("");
    TestClient client(mInterface->GetBoundPort(), sBridge, "h3");

    ASSERT_TRUE(RunUntil([&] { return client.IsClosed(); }, {&client}, 2000));
    EXPECT_FALSE(mInterface->IsConnected());
    EXPECT_EQ(Counters().mConnections, 0u);
}

TEST_F(PosixNetRcpQuic, BadLengthClosesConnection)
{
    Open("");
    TestClient client(mInterface->GetBoundPort(), sBridge, "spinel");

    ASSERT_TRUE(RunUntil([&] { return mInterface->IsConnected(); }, {&client}, 2000));
    ASSERT_TRUE(client.OpenStream());
    client.SendRaw(Bytes{0x00, 0x00});

    ASSERT_TRUE(RunUntil([&] { return !mInterface->IsConnected(); }, {&client}, 2000));
    EXPECT_EQ(Counters().mStreamErrors, 1u);
    EXPECT_TRUE(RunUntil([&] { return client.IsClosed(); }, {&client}, 2000));
}

TEST_F(PosixNetRcpQuic, NewConnectionReplacesOld)
{
    Open("");
    TestClient first(mInterface->GetBoundPort(), sBridge, "spinel");

    ASSERT_TRUE(RunUntil([&] { return mInterface->IsConnected(); }, {&first}, 2000));

    TestClient second(mInterface->GetBoundPort(), sBridge, "spinel");

    ASSERT_TRUE(RunUntil([&] { return Counters().mConnections == 2 && first.IsClosed(); }, {&first, &second}, 2000));
    EXPECT_TRUE(mInterface->IsConnected());

    ASSERT_TRUE(second.OpenStream());
    second.SendFrame(Bytes{0x80, 0x06});
    ASSERT_TRUE(RunUntil([&] { return mCounter.mCount == 1; }, {&second}, 2000));
}

TEST_F(PosixNetRcpQuic, IdleTimeoutEndsConnection)
{
    Open("&idle-timeout-ms=300");
    TestClient client(mInterface->GetBoundPort(), sBridge, "spinel");

    ASSERT_TRUE(RunUntil([&] { return mInterface->IsConnected(); }, {&client}, 2000));

    // The client goes silent: the host's keep-alives go unanswered and the idle timeout ends the connection.
    ASSERT_TRUE(RunUntil([&] { return !mInterface->IsConnected(); }, {}, 3000));
    EXPECT_EQ(Counters().mIdleTimeouts, 1u);
}

TEST_F(PosixNetRcpQuic, DeinitAfterTimersRanClosesCleanly)
{
    Open("");
    TestClient client(mInterface->GetBoundPort(), sBridge, "spinel");

    ASSERT_TRUE(RunUntil([&] { return mInterface->IsConnected(); }, {&client}, 2000));

    // Only the host's timers run for a while (no datagram arrives), then the interface is torn down: closing must not
    // use a time older than what ngtcp2 has already seen.
    EXPECT_FALSE(RunUntil([&] { return !mInterface->IsConnected(); }, {}, 300));
    mInterface->Deinit();
    EXPECT_FALSE(mInterface->IsConnected());
    EXPECT_TRUE(RunUntil([&] { return client.IsClosed(); }, {&client}, 2000));
}

TEST_F(PosixNetRcpQuic, KeepAliveHoldsIdleConnection)
{
    Open("&idle-timeout-ms=300");
    TestClient client(mInterface->GetBoundPort(), sBridge, "spinel");

    ASSERT_TRUE(RunUntil([&] { return mInterface->IsConnected(); }, {&client}, 2000));
    EXPECT_FALSE(RunUntil([&] { return !mInterface->IsConnected(); }, {&client}, 1000));
    EXPECT_EQ(Counters().mIdleTimeouts, 0u);
}

TEST_F(PosixNetRcpQuic, HardwareResetClosesConnection)
{
    Open("&reset-wait-ms=100");
    TestClient client(mInterface->GetBoundPort(), sBridge, "spinel");

    ASSERT_TRUE(RunUntil([&] { return mInterface->IsConnected(); }, {&client}, 2000));

    // No bridge connects within the wait; the old connection was closed with CONNECTION_CLOSE.
    EXPECT_EQ(mInterface->HardwareReset(), OT_ERROR_RESPONSE_TIMEOUT);
    EXPECT_FALSE(mInterface->IsConnected());
    EXPECT_TRUE(RunUntil([&] { return client.IsClosed(); }, {&client}, 2000));
}

TEST_F(PosixNetRcpQuic, HardwareResetWaitsForNewConnection)
{
    Open("");
    TestClient first(mInterface->GetBoundPort(), sBridge, "spinel");

    ASSERT_TRUE(RunUntil([&] { return mInterface->IsConnected(); }, {&first}, 2000));

    // A new bridge connection runs its side of the handshake while the host waits in HardwareReset().
    TestClient        second(mInterface->GetBoundPort(), sBridge, "spinel");
    std::atomic<bool> stop(false);
    std::thread       bridge([&] {
        uint64_t end = NowNs() + 3000000000ull;

        while (!stop && NowNs() < end)
        {
            second.Step();
            usleep(1000);
        }
    });

    EXPECT_EQ(mInterface->HardwareReset(), OT_ERROR_NONE);
    stop = true;
    bridge.join();

    EXPECT_TRUE(mInterface->IsConnected());
    EXPECT_EQ(Counters().mConnections, 2u);
    EXPECT_TRUE(RunUntil([&] { return first.IsClosed(); }, {&first, &second}, 2000));

    ASSERT_TRUE(second.OpenStream());
    second.SendFrame(Bytes{0x80, 0x06});
    ASSERT_TRUE(RunUntil([&] { return mCounter.mCount == 1; }, {&second}, 2000));
}

} // namespace
} // namespace NetRcp
} // namespace Posix
} // namespace ot
