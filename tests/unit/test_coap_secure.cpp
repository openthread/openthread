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

#include "test_platform.h"
#include "test_util.hpp"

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
    explicit TestCoapSecure(Instance &aInstance)
        : Coap::Dtls::Transport(aInstance, kNoLinkSecurity)
        , Coap::SecureSession(aInstance, static_cast<Coap::Dtls::Transport &>(*this))
    {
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
};

static Error HandleClientTransmit(void *aContext, Message &aMessage, const Ip6::MessageInfo &aMessageInfo)
{
    OT_UNUSED_VARIABLE(aMessageInfo);
    static_cast<TestLink *>(aContext)->mClientToServer.Enqueue(aMessage);
    return kErrorNone;
}

static Error HandleServerTransmit(void *aContext, Message &aMessage, const Ip6::MessageInfo &aMessageInfo)
{
    OT_UNUSED_VARIABLE(aMessageInfo);
    static_cast<TestLink *>(aContext)->mServerToClient.Enqueue(aMessage);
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

static void PumpExchange(Instance               &aInstance,
                         TestCoapSecure         &aClient,
                         TestCoapSecure         &aServer,
                         TestLink               &aLink,
                         const Ip6::MessageInfo &aClientPeerInfo,
                         const Ip6::MessageInfo &aServerPeerInfo)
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

        client.Disconnect();
        PumpExchange(*instance, client, server, link, clientPeerInfo, serverPeerInfo);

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
#endif
#endif
    printf("All tests passed\n");
    return 0;
}
