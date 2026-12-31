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

#include <openthread/config.h>

#include <openthread/tasklet.h>

#include "coap/coap_secure.hpp"
#include "instance/instance.hpp"
#include "thread/key_manager.hpp"

#if OPENTHREAD_CONFIG_ENABLE_BUILTIN_MBEDTLS_MANAGEMENT && !OPENTHREAD_CONFIG_HEAP_EXTERNAL_ENABLE && \
    defined(MBEDTLS_PLATFORM_MEMORY)
#include <mbedtls/platform.h>
#include "common/heap.hpp"
#endif

#include "test_platform.h"
#include "test_util.hpp"

static uint32_t sNow = 1000;

extern "C" uint32_t otPlatAlarmMilliGetNow(void) { return sNow; }

namespace ot {

#if OPENTHREAD_CONFIG_SECURE_TRANSPORT_ENABLE

struct TestContext
{
    uint32_t   mFreedCount;
    uint32_t   mResponseCount;
    Error      mLastResponseError;
    Coap::Code mLastResponseCode;
};

static void HandleMessageFreed(const otMessage *aMessage, otError aError, void *aContext)
{
    OT_UNUSED_VARIABLE(aMessage);
    VerifyOrQuit((aError == kErrorNone) || (aError == kErrorDrop));
    static_cast<TestContext *>(aContext)->mFreedCount++;
}

static void HandleResponse(void *aContext, Coap::Msg *aMsg, Error aResult)
{
    TestContext *context = static_cast<TestContext *>(aContext);

    context->mResponseCount++;
    context->mLastResponseError = aResult;

    if (aMsg != nullptr)
    {
        context->mLastResponseCode = static_cast<Coap::Code>(aMsg->GetCode());
    }
}

static OwnedPtr<Coap::Message> AllocateTestMessage(Coap::SecureSession &aSession,
                                                   Coap::Type           aType,
                                                   TestContext         &aContext)
{
    OwnedPtr<Coap::Message> message;

    SuccessOrQuit(aSession.NewMessage(message));
    SuccessOrQuit(message->Init(aType, Coap::kCodePost));
    SuccessOrQuit(message->AppendUriPathOptions("t/s"));
    message->RegisterTxCallback(HandleMessageFreed, &aContext);

    return message;
}

void TestCoapSecureSendOwnedPtrFailure(void)
{
    Instance               *instance;
    Tmf::SecureAgent       *secureAgent;
    TestContext             context;
    OwnedPtr<Coap::Message> message;
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    uint16_t initialFreeBuffers;
#endif

    printf("TestCoapSecureSendOwnedPtrFailure()\n");

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    secureAgent = &instance->Get<Tmf::SecureAgent>();

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

    ClearAllBytes(context);

    message = AllocateTestMessage(*secureAgent, Coap::kTypeNonConfirmable, context);
    VerifyOrQuit(secureAgent->SendMessage(message.PassOwnership()) == kErrorInvalidState);
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == 1);

    message = AllocateTestMessage(*secureAgent, Coap::kTypeConfirmable, context);
    VerifyOrQuit(secureAgent->SendMessage(message.PassOwnership(), HandleResponse, &context) == kErrorInvalidState);
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == 2);
    VerifyOrQuit(context.mResponseCount == 0);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

    testFreeInstance(instance);
}

#if OPENTHREAD_CONFIG_COAP_SECURE_API_ENABLE
void TestCoapSecureSendResponseApiFailure(void)
{
    Instance               *instance;
    TestContext             context;
    OwnedPtr<Coap::Message> message;
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    uint16_t initialFreeBuffers;
#endif

    printf("TestCoapSecureSendResponseApiFailure()\n");

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

    ClearAllBytes(context);

    message = AllocateTestMessage(instance->Get<Coap::ApplicationCoapSecure>(), Coap::kTypeNonConfirmable, context);
    VerifyOrQuit(otCoapSecureSendResponse(instance, message.Get(), nullptr) == OT_ERROR_INVALID_STATE);
    VerifyOrQuit(context.mFreedCount == 0);

    message.Free();
    VerifyOrQuit(context.mFreedCount == 1);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

    testFreeInstance(instance);
}
#endif // OPENTHREAD_CONFIG_COAP_SECURE_API_ENABLE

#if defined(MBEDTLS_SSL_CLI_C) && defined(MBEDTLS_SSL_SRV_C)

static constexpr uint16_t kServerPort   = 5684;
static constexpr uint16_t kClientPort   = 5685;
static constexpr uint32_t kMaxPumpSteps = 200;

static const uint8_t kTestPsk[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};

class TestCoapSecure : public Coap::Dtls::Transport, public Coap::SecureSession
{
public:
    explicit TestCoapSecure(Instance &aInstance, bool aEnableKekUpdate = false)
        : Coap::Dtls::Transport(aInstance, kNoLinkSecurity)
        , Coap::SecureSession(aInstance, static_cast<Coap::Dtls::Transport &>(*this))
    {
        if (aEnableKekUpdate)
        {
            EnableKekUpdate();
        }
        Coap::Dtls::Transport::SetAcceptCallback(HandleAccept, this);
    }

private:
    static MeshCoP::SecureSession *HandleAccept(void *aContext, const Ip6::MessageInfo &aMessageInfo)
    {
        OT_UNUSED_VARIABLE(aMessageInfo);
        return static_cast<TestCoapSecure *>(aContext)->HandleAccept();
    }

    Coap::SecureSession *HandleAccept(void)
    {
        return IsSessionInUse() ? nullptr : static_cast<Coap::SecureSession *>(this);
    }
};

struct ConnectedTestContext
{
    TestContext     mBase;
    TestCoapSecure *mServer;
    uint32_t        mRequestCount;
};

struct TestLink
{
    MessageQueue mClientToServer;
    MessageQueue mServerToClient;
    uint32_t     mServerTxCount           = 0;
    Error        mClientTransmitError     = kErrorNone;
    uint32_t     mClientTransmitDropCount = 0;
    bool         mReturnNoBufsOnce        = false;
};

static Error HandleClientTransmit(void *aContext, OwnedPtr<Message> &&aMessage, const Ip6::MessageInfo &aMessageInfo)
{
    OT_UNUSED_VARIABLE(aMessageInfo);

    TestLink         *link = static_cast<TestLink *>(aContext);
    OwnedPtr<Message> message(aMessage.PassOwnership());
    Error             error = link->mClientTransmitError;

    VerifyOrQuit(message != nullptr);

    if (error == kErrorNone)
    {
        link->mClientToServer.Enqueue(message.PassOwnership());
    }
    else
    {
        link->mClientTransmitDropCount++;
    }

    return error;
}

static Error HandleServerTransmit(void *aContext, OwnedPtr<Message> &&aMessage, const Ip6::MessageInfo &aMessageInfo)
{
    OT_UNUSED_VARIABLE(aMessageInfo);

    TestLink         *link = static_cast<TestLink *>(aContext);
    OwnedPtr<Message> message(aMessage.PassOwnership());

    VerifyOrQuit(message != nullptr);

    if (link->mReturnNoBufsOnce)
    {
        link->mReturnNoBufsOnce = false;
        return kErrorNoBufs;
    }

    link->mServerTxCount++;
    link->mServerToClient.Enqueue(message.PassOwnership());
    return kErrorNone;
}

static void HandleServerRequest(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
{
    OT_UNUSED_VARIABLE(aMessageInfo);

    ConnectedTestContext *context = static_cast<ConnectedTestContext *>(aContext);
    const Coap::Message  &request = AsCoapMessage(aMessage);

    context->mRequestCount++;

    if (request.ReadType() == Coap::kTypeConfirmable)
    {
        OwnedPtr<Coap::Message> response = context->mServer->AllocateAndInitResponseFor(request);

        VerifyOrQuit(response != nullptr);
        response->RegisterTxCallback(HandleMessageFreed, &context->mBase);
        SuccessOrQuit(context->mServer->SendMessage(response.PassOwnership()));
        VerifyOrQuit(response == nullptr);
    }
}

static void PumpExchange(Instance                 &aInstance,
                         MeshCoP::SecureTransport &aClient,
                         MeshCoP::SecureTransport &aServer,
                         TestLink                 &aLink,
                         const Ip6::MessageInfo   &aClientPeerInfo,
                         const Ip6::MessageInfo   &aServerPeerInfo)
{
    uint32_t steps = 0;

    while (otTaskletsArePending(&aInstance) || (aLink.mClientToServer.GetHead() != nullptr) ||
           (aLink.mServerToClient.GetHead() != nullptr))
    {
        OwnedPtr<Message> message;

        VerifyOrQuit(++steps <= kMaxPumpSteps);

        while (otTaskletsArePending(&aInstance))
        {
            otTaskletsProcess(&aInstance);
        }

        if (aLink.mClientToServer.GetHead() != nullptr)
        {
            message.Reset(aLink.mClientToServer.GetHead());
            aLink.mClientToServer.Dequeue(*message);
            aServer.HandleReceive(*message, aClientPeerInfo);
        }

        if (aLink.mServerToClient.GetHead() != nullptr)
        {
            message.Reset(aLink.mServerToClient.GetHead());
            aLink.mServerToClient.Dequeue(*message);
            aClient.HandleReceive(*message, aServerPeerInfo);
        }
    }
}

void TestCoapSecureSendOwnedPtrConnected(void)
{
    Instance *instance;
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    uint16_t initialFreeBuffers;
#endif

    printf("TestCoapSecureSendOwnedPtrConnected()\n");

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

    {
        TestCoapSecure          server(*instance);
        TestCoapSecure          client(*instance);
        TestLink                link;
        ConnectedTestContext    context;
        Coap::Resource          resource("t/s", HandleServerRequest, &context);
        Ip6::SockAddr           serverSockAddr;
        Ip6::MessageInfo        clientPeerInfo;
        Ip6::MessageInfo        serverPeerInfo;
        OwnedPtr<Coap::Message> message;
        uint32_t                prevFreedCount;

        ClearAllBytes(context);
        context.mServer = &server;

        serverSockAddr.Clear();
        SuccessOrQuit(serverSockAddr.GetAddress().FromString("fe80::1"));
        serverSockAddr.SetPort(kServerPort);

        clientPeerInfo.Clear();
        SuccessOrQuit(clientPeerInfo.GetPeerAddr().FromString("fe80::2"));
        clientPeerInfo.SetPeerPort(kClientPort);

        serverPeerInfo.Clear();
        serverPeerInfo.SetPeerAddr(serverSockAddr.GetAddress());
        serverPeerInfo.SetPeerPort(kServerPort);

        SuccessOrQuit(server.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(client.SetPsk(kTestPsk, sizeof(kTestPsk)));

        server.AddResource(resource);

        SuccessOrQuit(server.Open(HandleServerTransmit, &link));
        SuccessOrQuit(client.Open(HandleClientTransmit, &link));

        SuccessOrQuit(client.Connect(serverSockAddr));
        PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);

        VerifyOrQuit(client.IsConnected());
        VerifyOrQuit(server.IsConnected());

        SuccessOrQuit(client.NewMessage(message));
        message->RegisterTxCallback(HandleMessageFreed, &context.mBase);
        VerifyOrQuit(client.SendMessage(message.PassOwnership()) == kErrorParse);
        VerifyOrQuit(message == nullptr);
        VerifyOrQuit(context.mBase.mFreedCount == 1);

        SuccessOrQuit(client.NewMessage(message));
        message->RegisterTxCallback(HandleMessageFreed, &context.mBase);
        VerifyOrQuit(client.SendMessage(message.PassOwnership(), HandleResponse, &context.mBase) == kErrorParse);
        VerifyOrQuit(message == nullptr);
        VerifyOrQuit(context.mBase.mFreedCount == 2);
        VerifyOrQuit(context.mBase.mResponseCount == 0);

        prevFreedCount = context.mBase.mFreedCount;
        message        = AllocateTestMessage(client, Coap::kTypeNonConfirmable, context.mBase);
        SuccessOrQuit(client.SendMessage(message.PassOwnership()));
        VerifyOrQuit(message == nullptr);
        VerifyOrQuit(context.mBase.mFreedCount == prevFreedCount);
        PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);
        VerifyOrQuit(context.mRequestCount == 1);
        VerifyOrQuit(context.mBase.mFreedCount == prevFreedCount + 1);

        prevFreedCount = context.mBase.mFreedCount;
        message        = AllocateTestMessage(client, Coap::kTypeConfirmable, context.mBase);
        SuccessOrQuit(client.SendMessage(message.PassOwnership(), HandleResponse, &context.mBase));
        VerifyOrQuit(message == nullptr);
        VerifyOrQuit(context.mBase.mFreedCount == prevFreedCount);
        PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);
        VerifyOrQuit(context.mRequestCount == 2);
        VerifyOrQuit(context.mBase.mResponseCount == 1);
        VerifyOrQuit(context.mBase.mLastResponseError == kErrorNone);
        VerifyOrQuit(context.mBase.mLastResponseCode == Coap::kCodeChanged);
        VerifyOrQuit(context.mBase.mFreedCount == prevFreedCount + 2);

        {
            static const uint8_t kSamplePayload[] = {0xde, 0xad, 0xbe, 0xef};
#if !OPENTHREAD_CONFIG_TLS_API_ENABLE
            static constexpr uint16_t kOversizedPayloadLength = 1152 + 1;
#else
            static constexpr uint16_t kOversizedPayloadLength = OPENTHREAD_CONFIG_DTLS_APPLICATION_DATA_MAX_LENGTH + 1;
#endif
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            uint16_t prevFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif
            OwnedPtr<Message> rawMessage;

            prevFreedCount = context.mBase.mFreedCount;
            SuccessOrQuit(instance->Get<MessagePool>().Allocate(Message::kTypeOther, rawMessage));
            SuccessOrQuit(rawMessage->SetLength(kOversizedPayloadLength));
            rawMessage->RegisterTxCallback(HandleMessageFreed, &context.mBase);
            VerifyOrQuit(client.Send(rawMessage.PassOwnership()) == kErrorNoBufs);
            VerifyOrQuit(rawMessage == nullptr);
            VerifyOrQuit(context.mBase.mFreedCount == prevFreedCount + 1);
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == prevFreeBuffers);
#endif

            link.mClientTransmitError = kErrorNoBufs;
            prevFreedCount            = context.mBase.mFreedCount;
            SuccessOrQuit(instance->Get<MessagePool>().Allocate(Message::kTypeOther, rawMessage));
            SuccessOrQuit(rawMessage->AppendBytes(kSamplePayload, sizeof(kSamplePayload)));
            rawMessage->RegisterTxCallback(HandleMessageFreed, &context.mBase);
            VerifyOrQuit(client.Send(rawMessage.PassOwnership()) == kErrorNoBufs);
            VerifyOrQuit(rawMessage == nullptr);
            VerifyOrQuit(context.mBase.mFreedCount == prevFreedCount + 1);
            VerifyOrQuit(link.mClientTransmitDropCount == 1);
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == prevFreeBuffers);
#endif

            link.mClientTransmitError = kErrorFailed;
            prevFreedCount            = context.mBase.mFreedCount;
            SuccessOrQuit(instance->Get<MessagePool>().Allocate(Message::kTypeOther, rawMessage));
            SuccessOrQuit(rawMessage->AppendBytes(kSamplePayload, sizeof(kSamplePayload)));
            rawMessage->RegisterTxCallback(HandleMessageFreed, &context.mBase);
            VerifyOrQuit(client.Send(rawMessage.PassOwnership()) == kErrorFailed);
            VerifyOrQuit(rawMessage == nullptr);
            VerifyOrQuit(context.mBase.mFreedCount == prevFreedCount + 1);
            VerifyOrQuit(link.mClientTransmitDropCount == 2);
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == prevFreeBuffers);
#endif

            link.mClientTransmitError = kErrorNone;

            client.Disconnect();
            PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);

            prevFreedCount = context.mBase.mFreedCount;
            SuccessOrQuit(instance->Get<MessagePool>().Allocate(Message::kTypeOther, rawMessage));
            SuccessOrQuit(rawMessage->AppendBytes(kSamplePayload, sizeof(kSamplePayload)));
            rawMessage->RegisterTxCallback(HandleMessageFreed, &context.mBase);
            VerifyOrQuit(client.Send(rawMessage.PassOwnership()) != kErrorNone);
            VerifyOrQuit(rawMessage == nullptr);
            VerifyOrQuit(context.mBase.mFreedCount == prevFreedCount + 1);
        }

        client.Cleanup();
        server.Cleanup();
        client.Close();
        server.Close();
        PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);

        server.RemoveResource(resource);
        link.mClientToServer.DequeueAndFreeAll();
        link.mServerToClient.DequeueAndFreeAll();
    }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

    testFreeInstance(instance);
}

static const uint8_t kWrongPsk[]   = {0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10};
static const uint8_t kSentinelByte = 0x5a;
#if OPENTHREAD_CONFIG_COAP_SECURE_API_ENABLE && defined(MBEDTLS_KEY_EXCHANGE_PSK_ENABLED)
static const uint8_t kPskIdentity[] = {'o', 't', '-', 't', 'e', 's', 't', '-', 'p', 's', 'k'};
#endif

static void SetSentinelKek(Instance &aInstance, Kek &aOutKek)
{
    memset(aOutKek.m8, kSentinelByte, sizeof(aOutKek.m8));
    aInstance.Get<KeyManager>().SetKek(aOutKek);
    VerifyOrQuit(aInstance.Get<KeyManager>().IsKekSet());
}

static void VerifyKekEquals(Instance &aInstance, const Kek &aExpected)
{
    Kek actual;

    VerifyOrQuit(aInstance.Get<KeyManager>().IsKekSet());
    aInstance.Get<KeyManager>().ExtractKek(actual);
    VerifyOrQuit(memcmp(actual.m8, aExpected.m8, sizeof(actual.m8)) == 0);
}

#if OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
struct KeylogVerifyContext
{
    uint32_t mExportCount;
    bool     mHaveExpectedKek;
    Kek      mExpectedKek;
};

static void HandleTestKeylog(
    void                       *aContext,
    mbedtls_ssl_key_export_type aType,
    const unsigned char        *aMasterSecret,
    size_t                      aMasterSecretLen,
    const unsigned char         aClientRandom[MeshCoP::SecureTransport::kSecureTransportRandomBufferSize],
    const unsigned char         aServerRandom[MeshCoP::SecureTransport::kSecureTransportRandomBufferSize],
    mbedtls_tls_prf_types       aTlsPrfType)
{
    KeylogVerifyContext *ctx = static_cast<KeylogVerifyContext *>(aContext);

    VerifyOrQuit(ctx != nullptr);

    if (aType == MBEDTLS_SSL_KEY_EXPORT_TLS12_MASTER_SECRET)
    {
        unsigned char        keyBlock[MeshCoP::SecureTransport::kSecureTransportKeyBlockSize];
        unsigned char        randBytes[2 * MeshCoP::SecureTransport::kSecureTransportRandomBufferSize];
        Crypto::Sha256       sha256;
        Crypto::Sha256::Hash digest;

        ctx->mExportCount++;

        memcpy(randBytes, aServerRandom, MeshCoP::SecureTransport::kSecureTransportRandomBufferSize);
        memcpy(randBytes + MeshCoP::SecureTransport::kSecureTransportRandomBufferSize, aClientRandom,
               MeshCoP::SecureTransport::kSecureTransportRandomBufferSize);

        if (mbedtls_ssl_tls_prf(aTlsPrfType, aMasterSecret, aMasterSecretLen, "key expansion", randBytes,
                                sizeof(randBytes), keyBlock, sizeof(keyBlock)) == 0)
        {
            sha256.Start();
            sha256.Update(keyBlock, sizeof(keyBlock));
            sha256.Finish(digest);
            memcpy(ctx->mExpectedKek.m8, digest.GetBytes(), sizeof(ctx->mExpectedKek.m8));
            ctx->mHaveExpectedKek = true;
        }
    }
}
#endif // OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT

static void SetupAddresses(Ip6::SockAddr    &aServerSockAddr,
                           Ip6::MessageInfo &aClientPeerInfo,
                           Ip6::MessageInfo &aServerPeerInfo)
{
    aServerSockAddr.Clear();
    SuccessOrQuit(aServerSockAddr.GetAddress().FromString("fe80::1"));
    aServerSockAddr.SetPort(kServerPort);

    aClientPeerInfo.Clear();
    SuccessOrQuit(aClientPeerInfo.GetPeerAddr().FromString("fe80::2"));
    aClientPeerInfo.SetPeerPort(kClientPort);

    aServerPeerInfo.Clear();
    aServerPeerInfo.SetPeerAddr(aServerSockAddr.GetAddress());
    aServerPeerInfo.SetPeerPort(kServerPort);
}

template <typename CoapType>
static void DrainAndClose(Instance &aInstance, CoapType &aClient, CoapType &aServer, TestLink &aLink)
{
    while (otTaskletsArePending(&aInstance))
    {
        otTaskletsProcess(&aInstance);
    }

    aClient.Disconnect();
    aServer.Disconnect();
    aClient.Cleanup();
    aServer.Cleanup();
    aClient.Close();
    aServer.Close();

    while (otTaskletsArePending(&aInstance))
    {
        otTaskletsProcess(&aInstance);
    }

    aLink.mClientToServer.DequeueAndFreeAll();
    aLink.mServerToClient.DequeueAndFreeAll();
}

void TestDtlsInvalidPskPreservesKek(void)
{
    Instance        *instance;
    Ip6::SockAddr    serverSockAddr;
    Ip6::MessageInfo clientPeerInfo;
    Ip6::MessageInfo serverPeerInfo;

    printf("TestDtlsInvalidPskPreservesKek()\n");

    SetupAddresses(serverSockAddr, clientPeerInfo, serverPeerInfo);

    // 1) Start with unset KEK: wrong-PSK handshake must leave IsKekSet() == false.
    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);
    VerifyOrQuit(!instance->Get<KeyManager>().IsKekSet());

    {
        TestCoapSecure server(*instance, /* aEnableKekUpdate */ true);
        TestCoapSecure client(*instance, /* aEnableKekUpdate */ true);
        TestLink       link;

        SuccessOrQuit(server.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(client.SetPsk(kWrongPsk, sizeof(kWrongPsk)));
        SuccessOrQuit(server.Open(HandleServerTransmit, &link));
        SuccessOrQuit(client.Open(HandleClientTransmit, &link));

        SuccessOrQuit(client.Connect(serverSockAddr));
        PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);

        VerifyOrQuit(!client.IsConnected());
        VerifyOrQuit(!server.IsConnected());
        VerifyOrQuit(!instance->Get<KeyManager>().IsKekSet());

        DrainAndClose(*instance, client, server, link);
        VerifyOrQuit(!instance->Get<KeyManager>().IsKekSet());
    }

    // 2) Set sentinel KEK: single and repeated wrong-PSK handshakes and cleanup must preserve it.
    {
        TestCoapSecure server(*instance, /* aEnableKekUpdate */ true);
        TestLink       link;
        Kek            origKek;

        SetSentinelKek(*instance, origKek);
        SuccessOrQuit(server.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(server.Open(HandleServerTransmit, &link));

        for (uint8_t attempt = 0; attempt < 5; attempt++)
        {
            TestCoapSecure client(*instance, /* aEnableKekUpdate */ true);
            uint8_t        badPsk[sizeof(kWrongPsk)];
#if OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
            KeylogVerifyContext serverKeylog;
            ClearAllBytes(serverKeylog);
            static_cast<MeshCoP::SecureTransport &>(server).SetKeylogCallback(HandleTestKeylog, &serverKeylog);
#endif

            link.mServerTxCount = 0;
            memcpy(badPsk, kWrongPsk, sizeof(badPsk));
            badPsk[0] ^= attempt;

            SuccessOrQuit(client.SetPsk(badPsk, sizeof(badPsk)));
            SuccessOrQuit(client.Open(HandleClientTransmit, &link));
            SuccessOrQuit(client.Connect(serverSockAddr));
            PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);

            VerifyOrQuit(!client.IsConnected());
            VerifyOrQuit(!server.IsConnected());
            VerifyOrQuit(link.mServerTxCount >= 2);
#if OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
            VerifyOrQuit(serverKeylog.mExportCount == 1);
#endif
            VerifyKekEquals(*instance, origKek);

            client.Disconnect();
            client.Cleanup();
            client.Close();

            server.Close();
            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }
            link.mClientToServer.DequeueAndFreeAll();
            link.mServerToClient.DequeueAndFreeAll();
            VerifyKekEquals(*instance, origKek);

            SuccessOrQuit(server.Open(HandleServerTransmit, &link));
        }

        server.Cleanup();
        server.Close();
        VerifyKekEquals(*instance, origKek);
    }

    testFreeInstance(instance);
}

void TestDtlsSessionReuseDiscardsStalePendingKek(void)
{
    Instance        *instance;
    Ip6::SockAddr    serverSockAddr;
    Ip6::MessageInfo clientPeerInfo;
    Ip6::MessageInfo serverPeerInfo;

    printf("TestDtlsSessionReuseDiscardsStalePendingKek()\n");

    SetupAddresses(serverSockAddr, clientPeerInfo, serverPeerInfo);
    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    {
        TestCoapSecure server(*instance, /* aEnableKekUpdate */ true);
        TestLink       link;
        Kek            origKek;

        SetSentinelKek(*instance, origKek);
        SuccessOrQuit(server.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(server.Open(HandleServerTransmit, &link));

        // Attempt 1: failed wrong-PSK handshake on reusable single server session.
        {
            TestCoapSecure badClient(*instance, /* aEnableKekUpdate */ true);
            SuccessOrQuit(badClient.SetPsk(kWrongPsk, sizeof(kWrongPsk)));
            SuccessOrQuit(badClient.Open(HandleClientTransmit, &link));
            SuccessOrQuit(badClient.Connect(serverSockAddr));
            PumpExchange(*instance, badClient, server, link, clientPeerInfo, serverPeerInfo);

            VerifyOrQuit(!badClient.IsConnected());
            VerifyOrQuit(!server.IsConnected());
            VerifyKekEquals(*instance, origKek);

            badClient.Disconnect();
            badClient.Cleanup();
            badClient.Close();
            link.mClientToServer.DequeueAndFreeAll();
            link.mServerToClient.DequeueAndFreeAll();
        }

        server.Close();
        while (otTaskletsArePending(instance))
        {
            otTaskletsProcess(instance);
        }
        SuccessOrQuit(server.Open(HandleServerTransmit, &link));
        VerifyKekEquals(*instance, origKek);

        // Attempt 2: valid-PSK handshake on reused server object must commit ONLY session #2's KEK.
        {
            TestCoapSecure validClient(*instance, /* aEnableKekUpdate */ true);
#if OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
            KeylogVerifyContext keylogCtx;
            ClearAllBytes(keylogCtx);
            static_cast<MeshCoP::SecureTransport &>(server).SetKeylogCallback(HandleTestKeylog, &keylogCtx);
#endif

            SuccessOrQuit(validClient.SetPsk(kTestPsk, sizeof(kTestPsk)));
            SuccessOrQuit(validClient.Open(HandleClientTransmit, &link));
            SuccessOrQuit(validClient.Connect(serverSockAddr));
            PumpExchange(*instance, validClient, server, link, clientPeerInfo, serverPeerInfo);

            VerifyOrQuit(validClient.IsConnected());
            VerifyOrQuit(server.IsConnected());
            VerifyOrQuit(instance->Get<KeyManager>().IsKekSet());

#if OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
            VerifyOrQuit(keylogCtx.mExportCount == 1);
            VerifyOrQuit(keylogCtx.mHaveExpectedKek);
            VerifyKekEquals(*instance, keylogCtx.mExpectedKek);
#endif
            {
                Kek current;
                instance->Get<KeyManager>().ExtractKek(current);
                VerifyOrQuit(memcmp(current.m8, origKek.m8, sizeof(origKek.m8)) != 0);
            }

            DrainAndClose(*instance, validClient, server, link);
        }
    }

    // Attempt 3: authenticated EC-JPAKE handshake on non-KEK transports must not alter KeyManager KEK.
    {
        TestCoapSecure nonKekServer(*instance);
        TestCoapSecure nonKekClient(*instance);
        TestLink       link;
        Kek            origKek;

        SetSentinelKek(*instance, origKek);
        SuccessOrQuit(nonKekServer.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(nonKekClient.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(nonKekServer.Open(HandleServerTransmit, &link));
        SuccessOrQuit(nonKekClient.Open(HandleClientTransmit, &link));

        SuccessOrQuit(nonKekClient.Connect(serverSockAddr));
        PumpExchange(*instance, nonKekClient, nonKekServer, link, clientPeerInfo, serverPeerInfo);

        VerifyOrQuit(nonKekClient.IsConnected());
        VerifyOrQuit(nonKekServer.IsConnected());
        VerifyKekEquals(*instance, origKek);

        DrainAndClose(*instance, nonKekClient, nonKekServer, link);
        VerifyKekEquals(*instance, origKek);
    }

    testFreeInstance(instance);
}

#if OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
void TestDtlsTimeoutAndCancellationDiscardPendingKek(void)
{
    Instance        *instance;
    Ip6::SockAddr    serverSockAddr;
    Ip6::MessageInfo clientPeerInfo;
    Ip6::MessageInfo serverPeerInfo;

    printf("TestDtlsTimeoutAndCancellationDiscardPendingKek()\n");

    SetupAddresses(serverSockAddr, clientPeerInfo, serverPeerInfo);
    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    // Interrupt after client key export (ClientKeyExchange) before server Finished arrives.
    for (uint8_t mode = 0; mode < 3; mode++)
    {
        TestCoapSecure      server(*instance, /* aEnableKekUpdate */ true);
        TestCoapSecure      client(*instance, /* aEnableKekUpdate */ true);
        TestLink            link;
        Kek                 origKek;
        uint32_t            steps = 0;
        KeylogVerifyContext clientKeylog;

        ClearAllBytes(clientKeylog);
        static_cast<MeshCoP::SecureTransport &>(client).SetKeylogCallback(HandleTestKeylog, &clientKeylog);

        SetSentinelKek(*instance, origKek);
        SuccessOrQuit(server.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(client.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(server.Open(HandleServerTransmit, &link));
        SuccessOrQuit(client.Open(HandleClientTransmit, &link));

        SuccessOrQuit(client.Connect(serverSockAddr));

        while (otTaskletsArePending(instance) || (link.mClientToServer.GetHead() != nullptr) ||
               (link.mServerToClient.GetHead() != nullptr))
        {
            OwnedPtr<Message> message;

            VerifyOrQuit(++steps <= kMaxPumpSteps);

            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }

            if (link.mServerToClient.GetHead() != nullptr)
            {
                message.Reset(link.mServerToClient.GetHead());
                link.mServerToClient.Dequeue(*message);
                client.HandleReceive(*message, serverPeerInfo);
            }

            if (clientKeylog.mExportCount > 0)
            {
                break;
            }

            if (link.mClientToServer.GetHead() != nullptr)
            {
                message.Reset(link.mClientToServer.GetHead());
                link.mClientToServer.Dequeue(*message);
                server.HandleReceive(*message, clientPeerInfo);
            }
        }

        VerifyOrQuit(clientKeylog.mExportCount == 1);
        VerifyOrQuit(!client.IsConnected());
        VerifyOrQuit(!server.IsConnected());
        VerifyKekEquals(*instance, origKek);

        if (mode == 0)
        {
            client.Disconnect();
        }
        else if (mode == 1)
        {
            client.Close();
        }
        else
        {
            client.DisconnectTimeout();
        }

        VerifyKekEquals(*instance, origKek);
        DrainAndClose(*instance, client, server, link);
        VerifyKekEquals(*instance, origKek);
    }

    testFreeInstance(instance);
}
#endif // OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT

void TestDtlsKeyDerivationFailureAndCompatibility(void)
{
    Instance        *instance;
    Ip6::SockAddr    serverSockAddr;
    Ip6::MessageInfo clientPeerInfo;
    Ip6::MessageInfo serverPeerInfo;

    printf("TestDtlsKeyDerivationFailureAndCompatibility()\n");

    SetupAddresses(serverSockAddr, clientPeerInfo, serverPeerInfo);
    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    // 1) Corrupted handshake flight (tamper ClientKeyExchange/Finished flight): KEK must stay unchanged.
    {
        TestCoapSecure server(*instance, /* aEnableKekUpdate */ true);
        TestCoapSecure client(*instance, /* aEnableKekUpdate */ true);
        TestLink       link;
        Kek            origKek;
        uint32_t       steps          = 0;
        bool           tamperedFlight = false;

        SetSentinelKek(*instance, origKek);
        SuccessOrQuit(server.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(client.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(server.Open(HandleServerTransmit, &link));
        SuccessOrQuit(client.Open(HandleClientTransmit, &link));
        SuccessOrQuit(client.Connect(serverSockAddr));

        while (otTaskletsArePending(instance) || (link.mClientToServer.GetHead() != nullptr) ||
               (link.mServerToClient.GetHead() != nullptr))
        {
            OwnedPtr<Message> message;

            VerifyOrQuit(++steps <= kMaxPumpSteps);

            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }

            if (link.mClientToServer.GetHead() != nullptr)
            {
                message.Reset(link.mClientToServer.GetHead());
                link.mClientToServer.Dequeue(*message);

                if (!tamperedFlight && (steps >= 3) && (message->GetLength() > 20))
                {
                    uint16_t lastOffset = message->GetLength() - 1;
                    uint8_t  byte       = 0;

                    IgnoreError(message->Read(lastOffset, byte));
                    byte ^= 0xff;
                    message->Write(lastOffset, byte);
                    tamperedFlight = true;
                }

                server.HandleReceive(*message, clientPeerInfo);
            }

            if (link.mServerToClient.GetHead() != nullptr)
            {
                message.Reset(link.mServerToClient.GetHead());
                link.mServerToClient.Dequeue(*message);
                client.HandleReceive(*message, serverPeerInfo);
            }
        }

        VerifyOrQuit(tamperedFlight);
        VerifyOrQuit(!server.IsConnected());
        VerifyOrQuit(!client.IsConnected());
        VerifyKekEquals(*instance, origKek);

        DrainAndClose(*instance, client, server, link);
        VerifyKekEquals(*instance, origKek);
    }

#if OPENTHREAD_CONFIG_COAP_SECURE_API_ENABLE && defined(MBEDTLS_KEY_EXCHANGE_PSK_ENABLED)
    // 2) Non-ECJPAKE cipher suite compatibility (kPskWithAes128Ccm8) must NEVER overwrite KeyManager KEK.
    {
        Coap::ApplicationCoapSecure server(*instance, kNoLinkSecurity);
        Coap::ApplicationCoapSecure client(*instance, kNoLinkSecurity);
        TestLink                    link;
        Kek                         origKek;

        SetSentinelKek(*instance, origKek);
        server.SetPreSharedKey(kTestPsk, sizeof(kTestPsk), kPskIdentity, sizeof(kPskIdentity));
        client.SetPreSharedKey(kTestPsk, sizeof(kTestPsk), kPskIdentity, sizeof(kPskIdentity));

        SuccessOrQuit(server.Open(HandleServerTransmit, &link));
        SuccessOrQuit(client.Open(HandleClientTransmit, &link));
        SuccessOrQuit(client.Connect(serverSockAddr));

        PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);

        VerifyOrQuit(client.IsConnected());
        VerifyOrQuit(server.IsConnected());
        VerifyKekEquals(*instance, origKek);

        DrainAndClose(*instance, client, server, link);
        VerifyKekEquals(*instance, origKek);
    }
#endif // OPENTHREAD_CONFIG_COAP_SECURE_API_ENABLE && defined(MBEDTLS_KEY_EXCHANGE_PSK_ENABLED)

    testFreeInstance(instance);
}

#if defined(MBEDTLS_SSL_DTLS_HELLO_VERIFY)

struct ConnectCallbackTracker
{
    uint32_t                             mConnectedCount;
    uint32_t                             mDisconnectedCount;
    MeshCoP::SecureSession::ConnectEvent mLastEvent;

    static void HandleConnectEvent(MeshCoP::SecureSession::ConnectEvent aEvent, void *aContext)
    {
        ConnectCallbackTracker *self = static_cast<ConnectCallbackTracker *>(aContext);

        self->mLastEvent = aEvent;
        if (aEvent == MeshCoP::SecureSession::kConnected)
        {
            self->mConnectedCount++;
        }
        else
        {
            self->mDisconnectedCount++;
        }
    }
};

static void CaptureCookieLessClientHello(Instance            &aInstance,
                                         const Ip6::SockAddr &aServerSockAddr,
                                         uint8_t             *aOutBuf,
                                         uint16_t             aMaxLen,
                                         uint16_t            &aOutLen)
{
    TestCoapSecure dummyClient(aInstance);
    TestLink       link;

    aOutLen = 0;
    SuccessOrQuit(dummyClient.SetPsk(kTestPsk, sizeof(kTestPsk)));
    SuccessOrQuit(dummyClient.Open(HandleClientTransmit, &link));
    SuccessOrQuit(dummyClient.Connect(aServerSockAddr));

    while (otTaskletsArePending(&aInstance))
    {
        otTaskletsProcess(&aInstance);
    }

    VerifyOrQuit(link.mClientToServer.GetHead() != nullptr);
    OwnedPtr<Message> msg(link.mClientToServer.GetHead());
    link.mClientToServer.Dequeue(*msg);
    VerifyOrQuit(msg->GetLength() <= aMaxLen);
    aOutLen = msg->ReadBytes(0, aOutBuf, msg->GetLength());
    VerifyOrQuit(aOutLen > 25);

    dummyClient.Disconnect();
    dummyClient.Cleanup();
    dummyClient.Close();
    while (otTaskletsArePending(&aInstance))
    {
        otTaskletsProcess(&aInstance);
    }
    link.mClientToServer.DequeueAndFreeAll();
    link.mServerToClient.DequeueAndFreeAll();
}

void TestDtlsPreCookieWantWriteAndMalformed(void)
{
    Instance        *instance;
    Ip6::SockAddr    serverSockAddr;
    Ip6::MessageInfo clientPeerInfo;
    Ip6::MessageInfo serverPeerInfo;

    printf("TestDtlsPreCookieWantWriteAndMalformed()\n");

    SetupAddresses(serverSockAddr, clientPeerInfo, serverPeerInfo);
    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    {
        TestCoapSecure         server(*instance);
        TestCoapSecure         client(*instance);
        TestLink               link;
        ConnectCallbackTracker serverTracker;
        ConnectCallbackTracker clientTracker;

        ClearAllBytes(serverTracker);
        ClearAllBytes(clientTracker);

        SuccessOrQuit(server.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(client.SetPsk(kTestPsk, sizeof(kTestPsk)));
        server.SetConnectCallback(ConnectCallbackTracker::HandleConnectEvent, &serverTracker);
        client.SetConnectCallback(ConnectCallbackTracker::HandleConnectEvent, &clientTracker);
        SuccessOrQuit(server.Open(HandleServerTransmit, &link));
        SuccessOrQuit(client.Open(HandleClientTransmit, &link));

        // 1) Pre-cookie HelloVerifyRequest transmit hitting MBEDTLS_ERR_SSL_WANT_WRITE (kErrorNoBufs) must
        //    synchronously tear down the unverified session without firing disconnect callbacks.
        link.mReturnNoBufsOnce = true;
        SuccessOrQuit(client.Connect(serverSockAddr));
        while (otTaskletsArePending(instance))
        {
            otTaskletsProcess(instance);
        }
        VerifyOrQuit(link.mClientToServer.GetHead() != nullptr);
        {
            OwnedPtr<Message> firstHello(link.mClientToServer.GetHead());
            link.mClientToServer.Dequeue(*firstHello);
            server.HandleReceive(*firstHello, clientPeerInfo);
        }
        VerifyOrQuit(!link.mReturnNoBufsOnce);
        VerifyOrQuit(!server.IsConnectionActive());
        VerifyOrQuit(server.GetSessions().IsEmpty());
        VerifyOrQuit(serverTracker.mConnectedCount == 0);
        VerifyOrQuit(serverTracker.mDisconnectedCount == 0);

        // 2) Inject malformed/non-ClientHello datagrams: empty, 1-byte garbage, ChangeCipherSpec, ApplicationData,
        //    and warning alert. None may retain a session or invoke disconnect callbacks.
        static const uint8_t kOneByte[]   = {0xff};
        static const uint8_t kCcs[]       = {0x14, 0xfe, 0xfd, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0x01};
        static const uint8_t kAppData[]   = {0x17, 0xfe, 0xfd, 0, 0, 0, 0, 0, 0, 0, 2, 0, 4, 1, 2, 3, 4};
        static const uint8_t kWarnAlert[] = {0x15, 0xfe, 0xfd, 0, 0, 0, 0, 0, 0, 0, 3, 0, 2, 0x01, 0x00};

        struct Probe
        {
            const uint8_t *mBytes;
            uint16_t       mLen;
        };

        const Probe probes[] = {
            {nullptr, 0},
            {kOneByte, sizeof(kOneByte)},
            {kCcs, sizeof(kCcs)},
            {kAppData, sizeof(kAppData)},
            {kWarnAlert, sizeof(kWarnAlert)},
        };

        for (size_t i = 0; i < OT_ARRAY_LENGTH(probes); i++)
        {
            Ip6::MessageInfo  spoofPeer = clientPeerInfo;
            OwnedPtr<Message> msg;

            spoofPeer.SetPeerPort(static_cast<uint16_t>(30000 + i));
            SuccessOrQuit(instance->Get<MessagePool>().Allocate(Message::kTypeOther, msg));
            if (probes[i].mLen > 0)
            {
                SuccessOrQuit(msg->AppendBytes(probes[i].mBytes, probes[i].mLen));
            }
            server.HandleReceive(*msg, spoofPeer);
            link.mServerToClient.DequeueAndFreeAll();
            VerifyOrQuit(!server.IsConnectionActive());
            VerifyOrQuit(server.GetSessions().IsEmpty());
            VerifyOrQuit(serverTracker.mConnectedCount == 0);
            VerifyOrQuit(serverTracker.mDisconnectedCount == 0);
        }

        // 3) Reset client and complete a legitimate handshake; verify normal connect & disconnect callbacks fire.
        client.Disconnect();
        client.Cleanup();
        client.Close();
        VerifyOrQuit(clientTracker.mDisconnectedCount == 1);
        ClearAllBytes(clientTracker);

        SuccessOrQuit(client.Open(HandleClientTransmit, &link));
        SuccessOrQuit(client.Connect(serverSockAddr));
        PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);

        VerifyOrQuit(client.IsConnected());
        VerifyOrQuit(server.IsConnected());
        VerifyOrQuit(serverTracker.mConnectedCount == 1);
        VerifyOrQuit(serverTracker.mDisconnectedCount == 0);
        VerifyOrQuit(clientTracker.mConnectedCount == 1);
        VerifyOrQuit(clientTracker.mDisconnectedCount == 0);

        DrainAndClose(*instance, client, server, link);
        VerifyOrQuit(serverTracker.mDisconnectedCount == 1);
        VerifyOrQuit(clientTracker.mDisconnectedCount == 1);
        VerifyOrQuit(clientTracker.mLastEvent == MeshCoP::SecureSession::kDisconnectedLocalClosed);
    }

    testFreeInstance(instance);
}

void TestDtlsCookieTimeExpirationAndFlood(void)
{
    Instance        *instance;
    Ip6::SockAddr    serverSockAddr;
    Ip6::MessageInfo clientPeerInfo;
    Ip6::MessageInfo serverPeerInfo;
    uint8_t          spoofHello[512];
    uint16_t         spoofHelloLen = 0;

    printf("TestDtlsCookieTimeExpirationAndFlood()\n");

    SetupAddresses(serverSockAddr, clientPeerInfo, serverPeerInfo);
    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    CaptureCookieLessClientHello(*instance, serverSockAddr, spoofHello, sizeof(spoofHello), spoofHelloLen);

    // 1) Wraparound + >60 intervening cookie issuances: cookie must remain valid across uint32_t wraparound and
    //    despite 75 intervening cookie challenges within <60s.
    {
        TestCoapSecure         server(*instance);
        TestCoapSecure         client(*instance);
        TestLink               link;
        ConnectCallbackTracker serverTracker;
        OwnedPtr<Message>      heldFlight2;

        ClearAllBytes(serverTracker);
        sNow = 0xffffff00u;

        SuccessOrQuit(server.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(client.SetPsk(kTestPsk, sizeof(kTestPsk)));
        server.SetConnectCallback(ConnectCallbackTracker::HandleConnectEvent, &serverTracker);
        SuccessOrQuit(server.Open(HandleServerTransmit, &link));
        SuccessOrQuit(client.Open(HandleClientTransmit, &link));
        SuccessOrQuit(client.Connect(serverSockAddr));

        // Pump Flight 1 -> HVR -> Flight 2 generated by client, hold Flight 2.
        for (uint32_t step = 0; step < 10 && (heldFlight2 == nullptr); step++)
        {
            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }
            if (link.mClientToServer.GetHead() != nullptr)
            {
                OwnedPtr<Message> msg(link.mClientToServer.GetHead());
                link.mClientToServer.Dequeue(*msg);
                if (link.mServerTxCount == 0)
                {
                    server.HandleReceive(*msg, clientPeerInfo);
                }
                else
                {
                    heldFlight2 = msg.PassOwnership();
                    break;
                }
            }
            if (link.mServerToClient.GetHead() != nullptr)
            {
                OwnedPtr<Message> msg(link.mServerToClient.GetHead());
                link.mServerToClient.Dequeue(*msg);
                client.HandleReceive(*msg, serverPeerInfo);
            }
        }
        VerifyOrQuit(heldFlight2 != nullptr);

        // Wrap TimerMilli::GetNow() past 0x00000000 (500ms elapsed) and issue 75 intervening cookie challenges.
        sNow += 500;
        for (uint16_t i = 0; i < 75; i++)
        {
            Ip6::MessageInfo  spoofPeer = clientPeerInfo;
            OwnedPtr<Message> msg;

            spoofPeer.SetPeerPort(static_cast<uint16_t>(41000 + i));
            SuccessOrQuit(instance->Get<MessagePool>().Allocate(Message::kTypeOther, msg));
            SuccessOrQuit(msg->AppendBytes(spoofHello, spoofHelloLen));
            server.HandleReceive(*msg, spoofPeer);
            link.mServerToClient.DequeueAndFreeAll();
            VerifyOrQuit(!server.IsConnectionActive());
        }

        server.HandleReceive(*heldFlight2, clientPeerInfo);
        VerifyOrQuit(server.IsConnectionActive());
        PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);
        VerifyOrQuit(client.IsConnected());
        VerifyOrQuit(server.IsConnected());
        VerifyOrQuit(serverTracker.mConnectedCount == 1);

        DrainAndClose(*instance, client, server, link);
    }

    // 2) Elapsed-time expiration (>60s) must reject an otherwise valid cookie even with zero intervening packets.
    {
        TestCoapSecure         server(*instance);
        TestCoapSecure         client(*instance);
        TestLink               link;
        ConnectCallbackTracker serverTracker;
        OwnedPtr<Message>      expiredFlight2;

        ClearAllBytes(serverTracker);
        sNow = 10000;

        SuccessOrQuit(server.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(client.SetPsk(kTestPsk, sizeof(kTestPsk)));
        server.SetConnectCallback(ConnectCallbackTracker::HandleConnectEvent, &serverTracker);
        SuccessOrQuit(server.Open(HandleServerTransmit, &link));
        SuccessOrQuit(client.Open(HandleClientTransmit, &link));
        SuccessOrQuit(client.Connect(serverSockAddr));

        for (uint32_t step = 0; step < 10 && (expiredFlight2 == nullptr); step++)
        {
            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }
            if (link.mClientToServer.GetHead() != nullptr)
            {
                OwnedPtr<Message> msg(link.mClientToServer.GetHead());
                link.mClientToServer.Dequeue(*msg);
                if (link.mServerTxCount == 0)
                {
                    server.HandleReceive(*msg, clientPeerInfo);
                }
                else
                {
                    expiredFlight2 = msg.PassOwnership();
                    break;
                }
            }
            if (link.mServerToClient.GetHead() != nullptr)
            {
                OwnedPtr<Message> msg(link.mServerToClient.GetHead());
                link.mServerToClient.Dequeue(*msg);
                client.HandleReceive(*msg, serverPeerInfo);
            }
        }
        VerifyOrQuit(expiredFlight2 != nullptr);

        // Advance time by 61 seconds (past 60s cookie timeout).
        sNow += 61 * Time::kOneSecondInMsec;
        link.mServerTxCount = 0;
        server.HandleReceive(*expiredFlight2, clientPeerInfo);

        // Expired cookie must fail verification -> immediate pre-cookie teardown, new HVR emitted, 0 callbacks.
        VerifyOrQuit(link.mServerTxCount == 1);
        VerifyOrQuit(!server.IsConnectionActive());
        VerifyOrQuit(server.GetSessions().IsEmpty());
        VerifyOrQuit(serverTracker.mConnectedCount == 0);
        VerifyOrQuit(serverTracker.mDisconnectedCount == 0);

        DrainAndClose(*instance, client, server, link);
    }

    sNow = 1000;
    testFreeInstance(instance);
}

#if OPENTHREAD_CONFIG_ENABLE_BUILTIN_MBEDTLS_MANAGEMENT && !OPENTHREAD_CONFIG_HEAP_EXTERNAL_ENABLE && \
    defined(MBEDTLS_PLATFORM_MEMORY)
struct FaultInjectAllocator
{
    static uint32_t sFailOnCalloc;
    static uint32_t sCallocCount;

    static void *CAlloc(size_t aCount, size_t aSize)
    {
        sCallocCount++;
        if ((sFailOnCalloc > 0) && (sCallocCount == sFailOnCalloc))
        {
            return nullptr;
        }
        return Heap::CAlloc(aCount, aSize);
    }

    static void Free(void *aPointer) { Heap::Free(aPointer); }
};

uint32_t FaultInjectAllocator::sFailOnCalloc = 0;
uint32_t FaultInjectAllocator::sCallocCount  = 0;
#endif // OPENTHREAD_CONFIG_ENABLE_BUILTIN_MBEDTLS_MANAGEMENT && !OPENTHREAD_CONFIG_HEAP_EXTERNAL_ENABLE &&
       // defined(MBEDTLS_PLATFORM_MEMORY)

static void HandleAutoCloseCount(void *aContext) { (*static_cast<uint32_t *>(aContext))++; }

#if OPENTHREAD_CONFIG_ENABLE_BUILTIN_MBEDTLS_MANAGEMENT && !OPENTHREAD_CONFIG_HEAP_EXTERNAL_ENABLE && \
    defined(MBEDTLS_PLATFORM_MEMORY)
class TestMultiSession : public Coap::SecureSession
{
public:
    TestMultiSession(Instance &aInstance, Coap::Dtls::Transport &aTransport)
        : Coap::SecureSession(aInstance, aTransport)
    {
    }

    bool IsInUse(void) const { return IsSessionInUse(); }
};

class TestMultiCoapSecure : public Coap::Dtls::Transport
{
public:
    explicit TestMultiCoapSecure(Instance &aInstance)
        : Coap::Dtls::Transport(aInstance, kNoLinkSecurity)
        , mPool{
              TestMultiSession(aInstance, static_cast<Coap::Dtls::Transport &>(*this)),
              TestMultiSession(aInstance, static_cast<Coap::Dtls::Transport &>(*this)),
              TestMultiSession(aInstance, static_cast<Coap::Dtls::Transport &>(*this)),
          }
    {
        SetAcceptCallback(HandleAccept, this);
    }

    TestMultiSession &GetSession(uint8_t aIndex) { return mPool[aIndex]; }

private:
    static MeshCoP::SecureSession *HandleAccept(void *aContext, const Ip6::MessageInfo &aMessageInfo)
    {
        OT_UNUSED_VARIABLE(aMessageInfo);
        return static_cast<TestMultiCoapSecure *>(aContext)->HandleAccept();
    }

    Coap::SecureSession *HandleAccept(void)
    {
        Coap::SecureSession *selected = nullptr;

        for (TestMultiSession &session : mPool)
        {
            if (!session.IsInUse())
            {
                selected = &session;
                break;
            }
        }

        return selected;
    }

    TestMultiSession mPool[3];
};
#endif // OPENTHREAD_CONFIG_ENABLE_BUILTIN_MBEDTLS_MANAGEMENT && !OPENTHREAD_CONFIG_HEAP_EXTERNAL_ENABLE &&
       // defined(MBEDTLS_PLATFORM_MEMORY)

void TestDtlsCookiePortBindingAndSetupOom(void)
{
    Instance        *instance;
    Ip6::SockAddr    serverSockAddr;
    Ip6::MessageInfo clientPeerInfo;
    Ip6::MessageInfo serverPeerInfo;

    printf("TestDtlsCookiePortBindingAndSetupOom()\n");

    SetupAddresses(serverSockAddr, clientPeerInfo, serverPeerInfo);
    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    // 1) Cookie must bind both PeerAddr and PeerPort: replaying Flight 2 from the same IPv6 address
    //    on a different UDP port must fail cookie verification without consuming an attempt or retaining a session.
    {
        TestCoapSecure         server(*instance);
        TestCoapSecure         client(*instance);
        TestLink               link;
        ConnectCallbackTracker serverTracker;
        OwnedPtr<Message>      heldFlight2;
        uint32_t               autoCloseCount = 0;
        uint8_t                flight2Bytes[512];
        uint16_t               flight2Len;

        ClearAllBytes(serverTracker);

        SuccessOrQuit(server.SetPsk(kTestPsk, sizeof(kTestPsk)));
        SuccessOrQuit(client.SetPsk(kTestPsk, sizeof(kTestPsk)));
        server.SetConnectCallback(ConnectCallbackTracker::HandleConnectEvent, &serverTracker);
        SuccessOrQuit(server.SetMaxConnectionAttempts(1, HandleAutoCloseCount, &autoCloseCount));
        SuccessOrQuit(server.Open(HandleServerTransmit, &link));
        SuccessOrQuit(client.Open(HandleClientTransmit, &link));
        SuccessOrQuit(client.Connect(serverSockAddr));

        for (uint32_t step = 0; step < 10 && (heldFlight2 == nullptr); step++)
        {
            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }
            if (link.mClientToServer.GetHead() != nullptr)
            {
                OwnedPtr<Message> msg(link.mClientToServer.GetHead());
                link.mClientToServer.Dequeue(*msg);
                if (link.mServerTxCount == 0)
                {
                    server.HandleReceive(*msg, clientPeerInfo);
                }
                else
                {
                    heldFlight2 = msg.PassOwnership();
                    break;
                }
            }
            if (link.mServerToClient.GetHead() != nullptr)
            {
                OwnedPtr<Message> msg(link.mServerToClient.GetHead());
                link.mServerToClient.Dequeue(*msg);
                client.HandleReceive(*msg, serverPeerInfo);
            }
        }
        VerifyOrQuit(heldFlight2 != nullptr);
        VerifyOrQuit(heldFlight2->GetLength() <= sizeof(flight2Bytes));
        flight2Len = heldFlight2->ReadBytes(0, flight2Bytes, heldFlight2->GetLength());

        {
            Ip6::MessageInfo  wrongPortPeer = clientPeerInfo;
            OwnedPtr<Message> wrongPortMsg;

            wrongPortPeer.SetPeerPort(static_cast<uint16_t>(clientPeerInfo.GetPeerPort() + 1));
            SuccessOrQuit(instance->Get<MessagePool>().Allocate(Message::kTypeOther, wrongPortMsg));
            SuccessOrQuit(wrongPortMsg->AppendBytes(flight2Bytes, flight2Len));

            link.mServerTxCount = 0;
            server.HandleReceive(*wrongPortMsg, wrongPortPeer);
            link.mServerToClient.DequeueAndFreeAll();
            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }

            VerifyOrQuit(link.mServerTxCount == 1);
            VerifyOrQuit(!server.IsConnectionActive());
            VerifyOrQuit(server.GetSessions().IsEmpty());
            VerifyOrQuit(serverTracker.mConnectedCount == 0);
            VerifyOrQuit(serverTracker.mDisconnectedCount == 0);
            VerifyOrQuit(autoCloseCount == 0);
            VerifyOrQuit(!server.IsClosed());
        }

        // Now deliver Flight 2 from the matching PeerAddr + PeerPort -> succeeds.
        server.HandleReceive(*heldFlight2, clientPeerInfo);
        VerifyOrQuit(server.IsConnectionActive());
        PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);
        VerifyOrQuit(client.IsConnected());
        VerifyOrQuit(server.IsConnected());
        VerifyOrQuit(serverTracker.mConnectedCount == 1);
        VerifyOrQuit(autoCloseCount == 0);
        VerifyOrQuit(!server.IsClosed());

        DrainAndClose(*instance, client, server, link);
    }

#if OPENTHREAD_CONFIG_ENABLE_BUILTIN_MBEDTLS_MANAGEMENT && !OPENTHREAD_CONFIG_HEAP_EXTERNAL_ENABLE && \
    defined(MBEDTLS_PLATFORM_MEMORY)
    // 2) Pre-cookie SecureSession::Setup() OOM failures (including mbedtls_ssl_setup() and
    //    mbedtls_ssl_set_client_transport_id()) must consume zero connection attempts.
    {
        TestMultiCoapSecure    server(*instance);
        TestLink               link;
        ConnectCallbackTracker serverTracker;
        uint32_t               autoCloseCount = 0;
        uint8_t                spoofHello[512];
        uint16_t               spoofHelloLen = 0;

        sNow = 10000;
        CaptureCookieLessClientHello(*instance, serverSockAddr, spoofHello, sizeof(spoofHello), spoofHelloLen);

        ClearAllBytes(serverTracker);
        SuccessOrQuit(server.SetPsk(kTestPsk, sizeof(kTestPsk)));
        for (uint8_t idx = 0; idx < 3; idx++)
        {
            server.GetSession(idx).SetConnectCallback(ConnectCallbackTracker::HandleConnectEvent, &serverTracker);
        }
        SuccessOrQuit(server.SetMaxConnectionAttempts(2, HandleAutoCloseCount, &autoCloseCount));
        SuccessOrQuit(server.Open(HandleServerTransmit, &link));

        for (uint32_t failAt = 1; failAt <= 16; failAt++)
        {
            Ip6::MessageInfo  probePeer = clientPeerInfo;
            OwnedPtr<Message> msg;

            probePeer.SetPeerPort(static_cast<uint16_t>(35000 + failAt));
            SuccessOrQuit(instance->Get<MessagePool>().Allocate(Message::kTypeOther, msg));
            SuccessOrQuit(msg->AppendBytes(spoofHello, spoofHelloLen));

            FaultInjectAllocator::sCallocCount  = 0;
            FaultInjectAllocator::sFailOnCalloc = failAt;
            mbedtls_platform_set_calloc_free(FaultInjectAllocator::CAlloc, FaultInjectAllocator::Free);

            server.HandleReceive(*msg, probePeer);

            mbedtls_platform_set_calloc_free(Heap::CAlloc, Heap::Free);
            FaultInjectAllocator::sFailOnCalloc = 0;

            link.mServerToClient.DequeueAndFreeAll();
            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }

            VerifyOrQuit(server.GetSessions().IsEmpty());
            VerifyOrQuit(serverTracker.mConnectedCount == 0);
            VerifyOrQuit(serverTracker.mDisconnectedCount == 0);
            VerifyOrQuit(autoCloseCount == 0);
            VerifyOrQuit(!server.IsClosed());
        }

        // First genuine post-cookie handshake fails authentication -> consumes 1 of 2 attempts.
        {
            TestCoapSecure badClient(*instance);

            SuccessOrQuit(badClient.SetPsk(kWrongPsk, sizeof(kWrongPsk)));
            SuccessOrQuit(badClient.Open(HandleClientTransmit, &link));
            SuccessOrQuit(badClient.Connect(serverSockAddr));
            PumpExchange(*instance, badClient, server, link, clientPeerInfo, serverPeerInfo);

            VerifyOrQuit(!badClient.IsConnected());
            VerifyOrQuit(!server.GetSession(0).IsConnected());
            VerifyOrQuit(server.GetSession(0).IsConnectionActive());
            VerifyOrQuit(server.GetSession(0).IsInUse());
            VerifyOrQuit(autoCloseCount == 0);
            VerifyOrQuit(!server.IsClosed());

            badClient.Close();
            link.mClientToServer.DequeueAndFreeAll();
            link.mServerToClient.DequeueAndFreeAll();
        }

        // Second genuine post-cookie handshake with valid PSK succeeds -> consumes final attempt.
        {
            TestCoapSecure   goodClient(*instance);
            Ip6::MessageInfo goodPeerInfo = clientPeerInfo;

            goodPeerInfo.SetPeerPort(static_cast<uint16_t>(kClientPort + 10));
            SuccessOrQuit(goodClient.SetPsk(kTestPsk, sizeof(kTestPsk)));
            SuccessOrQuit(goodClient.Open(HandleClientTransmit, &link));
            SuccessOrQuit(goodClient.Connect(serverSockAddr));
            PumpExchange(*instance, goodClient, server, link, goodPeerInfo, serverPeerInfo);

            VerifyOrQuit(goodClient.IsConnected());
            VerifyOrQuit(server.GetSession(1).IsConnected());
            VerifyOrQuit(serverTracker.mConnectedCount == 1);
            VerifyOrQuit(autoCloseCount == 0);

            // Third connection attempt must be rejected immediately by HasNoRemainingConnectionAttempts().
            {
                TestCoapSecure   extraClient(*instance);
                Ip6::MessageInfo extraPeerInfo = clientPeerInfo;

                extraPeerInfo.SetPeerPort(static_cast<uint16_t>(kClientPort + 20));
                SuccessOrQuit(extraClient.SetPsk(kTestPsk, sizeof(kTestPsk)));
                SuccessOrQuit(extraClient.Open(HandleClientTransmit, &link));
                SuccessOrQuit(extraClient.Connect(serverSockAddr));

                while (otTaskletsArePending(instance))
                {
                    otTaskletsProcess(instance);
                }

                VerifyOrQuit(link.mClientToServer.GetHead() != nullptr);
                {
                    OwnedPtr<Message> msg(link.mClientToServer.GetHead());
                    link.mClientToServer.Dequeue(*msg);
                    server.HandleReceive(*msg, extraPeerInfo);
                }
                while (otTaskletsArePending(instance))
                {
                    otTaskletsProcess(instance);
                }

                VerifyOrQuit(link.mServerToClient.GetHead() == nullptr);
                VerifyOrQuit(!server.GetSession(2).IsInUse());
                VerifyOrQuit(!extraClient.IsConnected());

                extraClient.Disconnect();
                extraClient.Cleanup();
                extraClient.Close();
            }

            goodClient.Disconnect();
            goodClient.Cleanup();
            goodClient.Close();
        }

        server.Close();
        while (otTaskletsArePending(instance))
        {
            otTaskletsProcess(instance);
        }
        link.mClientToServer.DequeueAndFreeAll();
        link.mServerToClient.DequeueAndFreeAll();
    }

    sNow = 1000;
#endif // OPENTHREAD_CONFIG_ENABLE_BUILTIN_MBEDTLS_MANAGEMENT && !OPENTHREAD_CONFIG_HEAP_EXTERNAL_ENABLE &&
       // defined(MBEDTLS_PLATFORM_MEMORY)

    testFreeInstance(instance);
}

#endif // defined(MBEDTLS_SSL_DTLS_HELLO_VERIFY)

#endif // defined(MBEDTLS_SSL_CLI_C) && defined(MBEDTLS_SSL_SRV_C)

#endif // OPENTHREAD_CONFIG_SECURE_TRANSPORT_ENABLE

} // namespace ot

int main(void)
{
#if OPENTHREAD_CONFIG_SECURE_TRANSPORT_ENABLE
    ot::TestCoapSecureSendOwnedPtrFailure();
#if OPENTHREAD_CONFIG_COAP_SECURE_API_ENABLE
    ot::TestCoapSecureSendResponseApiFailure();
#endif
#if defined(MBEDTLS_SSL_CLI_C) && defined(MBEDTLS_SSL_SRV_C)
    ot::TestCoapSecureSendOwnedPtrConnected();
    ot::TestDtlsInvalidPskPreservesKek();
    ot::TestDtlsSessionReuseDiscardsStalePendingKek();
#if OPENTHREAD_CONFIG_MBEDTLS_PROVIDES_SSL_KEY_EXPORT
    ot::TestDtlsTimeoutAndCancellationDiscardPendingKek();
#endif
    ot::TestDtlsKeyDerivationFailureAndCompatibility();
#if defined(MBEDTLS_SSL_DTLS_HELLO_VERIFY)
    ot::TestDtlsPreCookieWantWriteAndMalformed();
    ot::TestDtlsCookieTimeExpirationAndFlood();
    ot::TestDtlsCookiePortBindingAndSetupOom();
#endif
#endif
#endif
    printf("All tests passed\n");
    return 0;
}
