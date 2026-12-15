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

#include <openthread/ip6.h>
#include <openthread/tasklet.h>

#include "instance/instance.hpp"

#include "test_platform.h"
#include "test_util.hpp"

namespace ot {

static constexpr uint16_t kTestRloc16 = 0x1000;

static uint8_t      sRadioTxFramePsdu[OT_RADIO_FRAME_MAX_SIZE];
static otRadioFrame sRadioTxFrame;

extern "C" {

otRadioFrame *otPlatRadioGetTransmitBuffer(otInstance *) { return &sRadioTxFrame; }

} // extern "C"

struct TestContext
{
    uint32_t     mFreedCount;
    uint32_t     mAbortCount;
    uint32_t     mResourceCount;
    Ip6::Address mLastDestAddr;
};

static void HandleMessageDropped(const otMessage *aMessage, otError aError, void *aContext)
{
    OT_UNUSED_VARIABLE(aMessage);
    VerifyOrQuit(aError == kErrorDrop);
    static_cast<TestContext *>(aContext)->mFreedCount++;
}

static void HandleMessageFreed(const otMessage *aMessage, otError aError, void *aContext)
{
    OT_UNUSED_VARIABLE(aMessage);
    VerifyOrQuit((aError == kErrorNone) || (aError == kErrorDrop));
    static_cast<TestContext *>(aContext)->mFreedCount++;
}

static void HandleResponse(void *aContext, Coap::Msg *aMsg, Error aResult)
{
    OT_UNUSED_VARIABLE(aMsg);
    VerifyOrQuit(aResult == kErrorAbort);
    static_cast<TestContext *>(aContext)->mAbortCount++;
}

static void HandleResourceRequest(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
{
    OT_UNUSED_VARIABLE(aMessage);

    TestContext *context = static_cast<TestContext *>(aContext);

    VerifyOrQuit(aMessageInfo->mPeerPort == Tmf::kUdpPort);
    VerifyOrQuit(aMessageInfo->mSockPort == Tmf::kUdpPort);
    context->mResourceCount++;
    context->mLastDestAddr = AsCoreType(&aMessageInfo->mSockAddr);
}

static void ProcessTasklets(Instance &aInstance)
{
    while (otTaskletsArePending(&aInstance))
    {
        otTaskletsProcess(&aInstance);
    }
}

static OwnedPtr<Tmf::Message> AllocateTestMessage(Tmf::Agent         &aAgent,
                                                  otMessageTxCallback aTxCallback,
                                                  TestContext        &aContext)
{
    OwnedPtr<Tmf::Message> message;

    message.Reset(aAgent.NewMessage());
    VerifyOrQuit(message != nullptr);
    SuccessOrQuit(message->Init(Coap::kTypeNonConfirmable, Coap::kCodePost));
    SuccessOrQuit(message->AppendUriPathOptions("t/u"));
    message->RegisterTxCallback(aTxCallback, &aContext);

    return message;
}

void TestTmfAgentSendOwnedPtrFailure(void)
{
    Instance              *instance;
    Tmf::Agent            *agent;
    Ip6::Address           dest;
    TestContext            context;
    OwnedPtr<Tmf::Message> message;
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    uint16_t initialFreeBuffers;
#endif

    printf("TestTmfAgentSendOwnedPtrFailure()\n");

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    agent = &instance->Get<Tmf::Agent>();
    dest  = Ip6::Address::GetLinkLocalAllNodesMulticast();

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

    // TMF agent is not started yet, so all sends fail with `kErrorInvalidState`
    // and must free the passed-in `OwnedPtr<Message>`.

    ClearAllBytes(context);

    message = AllocateTestMessage(*agent, HandleMessageDropped, context);
    VerifyOrQuit(agent->SendMessageTo(message.PassOwnership(), dest) == kErrorInvalidState);
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == 1);

    message = AllocateTestMessage(*agent, HandleMessageDropped, context);
    VerifyOrQuit(agent->SendMessageTo(message.PassOwnership(), dest, HandleResponse, &context) == kErrorInvalidState);
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == 2);

    message = AllocateTestMessage(*agent, HandleMessageDropped, context);
    VerifyOrQuit(agent->SendMessageAllowMulticastLoop(message.PassOwnership(), dest) == kErrorInvalidState);
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == 3);

    message = AllocateTestMessage(*agent, HandleMessageDropped, context);
    VerifyOrQuit(agent->SendMessageAllowMulticastLoop(message.PassOwnership(), dest, HandleResponse, &context) ==
                 kErrorInvalidState);
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == 4);

    message = AllocateTestMessage(*agent, HandleMessageDropped, context);
    VerifyOrQuit(agent->SendMessageToRloc(message.PassOwnership(), kTestRloc16) == kErrorInvalidState);
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == 5);

    message = AllocateTestMessage(*agent, HandleMessageDropped, context);
    VerifyOrQuit(agent->SendMessageToRloc(message.PassOwnership(), kTestRloc16, HandleResponse, &context) ==
                 kErrorInvalidState);
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == 6);

    message = AllocateTestMessage(*agent, HandleMessageDropped, context);
    VerifyOrQuit(agent->SendMessageToLeaderAloc(message.PassOwnership()) == kErrorInvalidState);
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == 7);

    message = AllocateTestMessage(*agent, HandleMessageDropped, context);
    VerifyOrQuit(agent->SendMessageToLeaderAloc(message.PassOwnership(), HandleResponse, &context) ==
                 kErrorInvalidState);
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == 8);

    VerifyOrQuit(context.mAbortCount == 0);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

    testFreeInstance(instance);
}

void TestTmfAgentSendOwnedPtrSuccess(void)
{
    Instance                  *instance;
    Tmf::Agent                *agent;
    Ip6::Address               dest;
    Ip6::Netif::UnicastAddress rlocAddr;
    Ip6::Netif::UnicastAddress leaderAlocAddr;
    TestContext                context;
    OwnedPtr<Tmf::Message>     message;
    Coap::Resource             resource("t/u", HandleResourceRequest, &context);
    uint32_t                   prevFreedCount;
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    uint16_t initialFreeBuffers;
#endif

    printf("TestTmfAgentSendOwnedPtrSuccess()\n");

    memset(&sRadioTxFrame, 0, sizeof(sRadioTxFrame));
    sRadioTxFrame.mPsdu = sRadioTxFramePsdu;

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    agent = &instance->Get<Tmf::Agent>();
    dest  = Ip6::Address::GetLinkLocalAllNodesMulticast();

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

    ClearAllBytes(context);

    agent->AddResource(resource);
    SuccessOrQuit(otIp6SetEnabled(instance, true));

    rlocAddr.InitAsThreadOriginMeshLocal();
    instance->Get<Mle::Mle>().ComposeRloc(kTestRloc16, rlocAddr.GetAddress());
    instance->Get<ThreadNetif>().AddUnicastAddress(rlocAddr);

    leaderAlocAddr.InitAsThreadOriginMeshLocal();
    instance->Get<Mle::Mle>().ComposeLeaderAloc(leaderAlocAddr.GetAddress());
    instance->Get<ThreadNetif>().AddUnicastAddress(leaderAlocAddr);

    prevFreedCount = context.mFreedCount;
    message        = AllocateTestMessage(*agent, HandleMessageFreed, context);
    SuccessOrQuit(agent->SendMessageTo(message.PassOwnership(), dest));
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == prevFreedCount);
    ProcessTasklets(*instance);
    VerifyOrQuit(context.mResourceCount == 0);

    prevFreedCount = context.mFreedCount;
    message        = AllocateTestMessage(*agent, HandleMessageFreed, context);
    SuccessOrQuit(agent->SendMessageTo(message.PassOwnership(), dest, HandleResponse, &context));
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == prevFreedCount);
    ProcessTasklets(*instance);
    VerifyOrQuit(context.mResourceCount == 0);

    prevFreedCount = context.mFreedCount;
    message        = AllocateTestMessage(*agent, HandleMessageFreed, context);
    SuccessOrQuit(agent->SendMessageAllowMulticastLoop(message.PassOwnership(), dest));
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == prevFreedCount);
    ProcessTasklets(*instance);
    VerifyOrQuit(context.mResourceCount == 1);
    VerifyOrQuit(context.mLastDestAddr == dest);

    prevFreedCount = context.mFreedCount;
    message        = AllocateTestMessage(*agent, HandleMessageFreed, context);
    SuccessOrQuit(agent->SendMessageAllowMulticastLoop(message.PassOwnership(), dest, HandleResponse, &context));
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == prevFreedCount);
    ProcessTasklets(*instance);
    VerifyOrQuit(context.mResourceCount == 2);
    VerifyOrQuit(context.mLastDestAddr == dest);

    prevFreedCount = context.mFreedCount;
    message        = AllocateTestMessage(*agent, HandleMessageFreed, context);
    SuccessOrQuit(agent->SendMessageToRloc(message.PassOwnership(), kTestRloc16));
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == prevFreedCount);
    ProcessTasklets(*instance);
    VerifyOrQuit(context.mResourceCount == 3);
    VerifyOrQuit(context.mLastDestAddr == rlocAddr.GetAddress());
    VerifyOrQuit(context.mFreedCount == prevFreedCount + 1);

    prevFreedCount = context.mFreedCount;
    message        = AllocateTestMessage(*agent, HandleMessageFreed, context);
    SuccessOrQuit(agent->SendMessageToRloc(message.PassOwnership(), kTestRloc16, HandleResponse, &context));
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == prevFreedCount);
    ProcessTasklets(*instance);
    VerifyOrQuit(context.mResourceCount == 4);
    VerifyOrQuit(context.mLastDestAddr == rlocAddr.GetAddress());
    VerifyOrQuit(context.mFreedCount == prevFreedCount + 1);

    prevFreedCount = context.mFreedCount;
    message        = AllocateTestMessage(*agent, HandleMessageFreed, context);
    SuccessOrQuit(agent->SendMessageToLeaderAloc(message.PassOwnership()));
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == prevFreedCount);
    ProcessTasklets(*instance);
    VerifyOrQuit(context.mResourceCount == 5);
    VerifyOrQuit(context.mLastDestAddr == leaderAlocAddr.GetAddress());
    VerifyOrQuit(context.mFreedCount == prevFreedCount + 1);

    prevFreedCount = context.mFreedCount;
    message        = AllocateTestMessage(*agent, HandleMessageFreed, context);
    SuccessOrQuit(agent->SendMessageToLeaderAloc(message.PassOwnership(), HandleResponse, &context));
    VerifyOrQuit(message == nullptr);
    VerifyOrQuit(context.mFreedCount == prevFreedCount);
    ProcessTasklets(*instance);
    VerifyOrQuit(context.mResourceCount == 6);
    VerifyOrQuit(context.mLastDestAddr == leaderAlocAddr.GetAddress());
    VerifyOrQuit(context.mFreedCount == prevFreedCount + 1);

    SuccessOrQuit(agent->AbortTransaction(HandleResponse, &context));
    VerifyOrQuit(context.mAbortCount == 4);

    instance->Get<ThreadNetif>().RemoveUnicastAddress(leaderAlocAddr);
    instance->Get<ThreadNetif>().RemoveUnicastAddress(rlocAddr);
    SuccessOrQuit(otIp6SetEnabled(instance, false));
    agent->RemoveResource(resource);
    VerifyOrQuit(context.mFreedCount == 8);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

    testFreeInstance(instance);
}

} // namespace ot

int main(void)
{
    ot::TestTmfAgentSendOwnedPtrFailure();
    ot::TestTmfAgentSendOwnedPtrSuccess();
    printf("All tests passed\n");
    return 0;
}
