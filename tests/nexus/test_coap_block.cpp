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

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

static otError TransmitHook(void *aContext, uint8_t *aBlock, uint32_t aPosition, uint16_t *aBlockLength, bool *aMore);

static bool       sRequestHandlerCalled         = false;
static bool       sReceiveHookCalled            = false;
static bool       sTransmitHookCalled           = false;
static bool       sReproductionResponseReceived = false;
static otCoapType sReproductionResponseType     = OT_COAP_TYPE_CONFIRMABLE;
static otCoapCode sReproductionResponseCode     = OT_COAP_CODE_EMPTY;

static void HandleReproductionResponse(void                *aContext,
                                       otMessage           *aMessage,
                                       const otMessageInfo *aMessageInfo,
                                       otError              aResult)
{
    OT_UNUSED_VARIABLE(aContext);
    OT_UNUSED_VARIABLE(aMessageInfo);
    OT_UNUSED_VARIABLE(aResult);

    sReproductionResponseReceived = true;
    if (aMessage != nullptr)
    {
        sReproductionResponseType = otCoapMessageGetType(aMessage);
        sReproductionResponseCode = otCoapMessageGetCode(aMessage);
    }
}

static void HandleRequest(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
{
    Instance               &instance = *static_cast<Instance *>(aContext);
    Coap::Message          &message  = AsCoapMessage(aMessage);
    Coap::Code              code     = static_cast<Coap::Code>(message.ReadCode());
    OwnedPtr<Coap::Message> response;

    sRequestHandlerCalled = true;

    if (code == Coap::kCodeGet)
    {
        SuccessOrQuit(instance.Get<Coap::ApplicationCoap>().NewMessage(response));
        SuccessOrQuit(response->InitAsResponse(Coap::kTypeAck, Coap::kCodeContent, message));

        Coap::Option::Iterator iterator;
        SuccessOrQuit(iterator.Init(message, Coap::kOptionBlock2));
        if (iterator.GetOption() != nullptr)
        {
            uint64_t blockValue = 0;
            SuccessOrQuit(iterator.ReadOptionValue(blockValue));
            uint32_t blockNum = static_cast<uint32_t>(blockValue >> 4);
            bool     more     = (blockNum < 2); // We send 3 blocks in total (0, 1, 2)

            Coap::BlockInfo blockInfo;
            blockInfo.mBlockNumber = blockNum;
            blockInfo.mBlockSzx    = static_cast<Coap::BlockSzx>(blockValue & 0x7);
            blockInfo.mMoreBlocks  = more;

            SuccessOrQuit(response->AppendBlockOption(Coap::kOptionBlock2, blockInfo));
        }

        SuccessOrQuit(instance.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
            *response, AsCoreType(aMessageInfo), nullptr, nullptr, &TransmitHook, nullptr, nullptr));
        response.Release();
    }
    else
    {
        SuccessOrQuit(instance.Get<Coap::ApplicationCoap>().NewMessage(response));
        SuccessOrQuit(response->InitAsResponse(Coap::kTypeAck, Coap::kCodeChanged, message));
        SuccessOrQuit(
            instance.Get<Coap::ApplicationCoap>().SendMessage(response.PassOwnership(), AsCoreType(aMessageInfo)));
    }
}

static otError ReceiveHook(void          *aContext,
                           const uint8_t *aBlock,
                           uint32_t       aPosition,
                           uint16_t       aBlockLength,
                           bool           aMore,
                           uint32_t       aTotalLength)
{
    OT_UNUSED_VARIABLE(aContext);
    OT_UNUSED_VARIABLE(aBlock);
    OT_UNUSED_VARIABLE(aPosition);
    OT_UNUSED_VARIABLE(aBlockLength);
    OT_UNUSED_VARIABLE(aMore);
    OT_UNUSED_VARIABLE(aTotalLength);
    sReceiveHookCalled = true;
    return OT_ERROR_NONE;
}

static otError TransmitHook(void *aContext, uint8_t *aBlock, uint32_t aPosition, uint16_t *aBlockLength, bool *aMore)
{
    OT_UNUSED_VARIABLE(aContext);

    const uint32_t kTotalLength = 48; // 3 blocks of 16 bytes
    otError        error        = OT_ERROR_NONE;

    VerifyOrExit(aPosition < kTotalLength, error = OT_ERROR_INVALID_ARGS);

    // Provide some data
    memset(aBlock, 0xaa, *aBlockLength);

    if (aPosition + *aBlockLength >= kTotalLength)
    {
        *aMore        = false;
        *aBlockLength = kTotalLength - aPosition;
    }
    else
    {
        *aMore = true;
    }

    sTransmitHookCalled = true;

exit:
    return error;
}

void TestCoapBlock(void)
{
    Core nexus;

    Node &leader = nexus.CreateNode();
    Node &router = nexus.CreateNode();

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

    Log("Form network");
    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(10 * 1000);
    VerifyOrQuit(router.Get<Mle::Mle>().IsChild() || router.Get<Mle::Mle>().IsRouter());

    // Start CoAP on Leader
    SuccessOrQuit(leader.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));

    Coap::ResourceBlockWise resource("test", &HandleRequest, &leader.GetInstance(), &ReceiveHook, &TransmitHook);

    leader.Get<Coap::ApplicationCoap>().AddBlockWiseResource(resource);

    // Start CoAP on Router
    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));

    // Router sends GET request
    OwnedPtr<Coap::Message> message;
    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->AppendUriPathOptions("test"));

    Coap::BlockInfo blockInfo;
    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

    Ip6::MessageInfo messageInfo;
    messageInfo.SetPeerAddr(leader.Get<Mle::Mle>().GetMeshLocalEid());
    messageInfo.SetPeerPort(OT_DEFAULT_COAP_PORT);

    sRequestHandlerCalled = false;
    sTransmitHookCalled   = false;
    sReceiveHookCalled    = false;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, nullptr, &TransmitHook, &ReceiveHook, nullptr));
    message.Release();

    nexus.AdvanceTime(5 * 1000);

    // Verify hooks were called
    VerifyOrQuit(sRequestHandlerCalled);
    VerifyOrQuit(sTransmitHookCalled); // Leader should transmit blocks
    VerifyOrQuit(sReceiveHookCalled);  // Router should receive blocks

    // Router sends PUT request
    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePut));
    SuccessOrQuit(message->AppendUriPathOptions("test"));

    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = true;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock1, blockInfo));

    sRequestHandlerCalled = false;
    sTransmitHookCalled   = false;
    sReceiveHookCalled    = false;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, nullptr, &TransmitHook, &ReceiveHook, nullptr));
    message.Release();

    nexus.AdvanceTime(5 * 1000);

    VerifyOrQuit(sRequestHandlerCalled);
    VerifyOrQuit(sTransmitHookCalled); // Router should transmit blocks
    VerifyOrQuit(sReceiveHookCalled);  // Leader should receive blocks

    // Stateless Block2 test case:
    // Router sends GET request with Block2 number 1 (NUM > 0) without a prior Block2 #0 request.
    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->AppendUriPathOptions("test"));

    blockInfo.mBlockNumber = 1;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

    sReproductionResponseReceived = false;
    sReproductionResponseCode     = OT_COAP_CODE_EMPTY;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &HandleReproductionResponse, nullptr, nullptr, nullptr));
    message.Release();

    nexus.AdvanceTime(5 * 1000);

    VerifyOrQuit(sReproductionResponseReceived);
    VerifyOrQuit(sReproductionResponseType == OT_COAP_TYPE_ACKNOWLEDGMENT);
    VerifyOrQuit(sReproductionResponseCode == OT_COAP_CODE_CONTENT);

    // Non-confirmable stateless Block2 request (NUM > 0) returns a non-confirmable 2.05 Content response.
    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeNonConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("test"));

    blockInfo.mBlockNumber = 1;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

    sReproductionResponseReceived = false;
    sReproductionResponseType     = OT_COAP_TYPE_CONFIRMABLE;
    sReproductionResponseCode     = OT_COAP_CODE_EMPTY;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &HandleReproductionResponse, nullptr, nullptr, nullptr));
    message.Release();

    nexus.AdvanceTime(5 * 1000);

    VerifyOrQuit(sReproductionResponseReceived);
    VerifyOrQuit(sReproductionResponseType == OT_COAP_TYPE_NON_CONFIRMABLE);
    VerifyOrQuit(sReproductionResponseCode == OT_COAP_CODE_CONTENT);

    // Out-of-range Block2 request (offset 48 >= kTotalLength 48) returns an error response.
    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->AppendUriPathOptions("test"));

    blockInfo.mBlockNumber = 3;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

    sReproductionResponseReceived = false;
    sReproductionResponseCode     = OT_COAP_CODE_EMPTY;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &HandleReproductionResponse, nullptr, nullptr, nullptr));
    message.Release();

    nexus.AdvanceTime(5 * 1000);

    VerifyOrQuit(sReproductionResponseReceived);
    VerifyOrQuit(sReproductionResponseCode == OT_COAP_CODE_INTERNAL_ERROR);

    leader.Get<Coap::ApplicationCoap>().RemoveBlockWiseResource(resource);
    IgnoreError(leader.Get<Coap::ApplicationCoap>().Stop());
    IgnoreError(router.Get<Coap::ApplicationCoap>().Stop());
}

enum EtagScenario : uint8_t
{
    kEtagMatching4Bytes,        // All blocks carry identical 4-byte ETag.
    kEtagMatching8Bytes,        // All blocks carry identical 8-byte (max length) ETag.
    kEtagMismatchOnMiddleBlock, // Block 0 has ETag A, block 1 (M=1) has ETag B.
    kEtagMismatchOnFinalBlock,  // Blocks 0 & 1 have ETag A, block 2 (M=0) has ETag B.
    kEtagLengthChangeMidway,    // Block 0 has 4-byte ETag, block 1 has 2-byte ETag.
    kEtagOmittedOnLaterBlock,   // Block 0 has ETag A, later blocks omit ETag.
    kEtagAddedOnLaterBlock,     // Block 0 has no ETag, later blocks include ETag A.
    kEtagZeroLength,            // First response carries a 0-byte ETag option.
    kEtagTooLong,               // First response carries a 9-byte (> max) ETag option.
    kEtagDuplicateOptions,      // First response carries duplicate ETag options.
};

struct EtagClientContext
{
    uint16_t mResponseCount;
    otError  mResult;
    uint16_t mBlocksReceived;
    uint32_t mTotalBytesReceived;
    uint32_t mExpectedNextPosition;
};

static EtagScenario sEtagScenario       = kEtagMatching4Bytes;
static uint16_t     sEtagServerRequests = 0;

static void HandleEtagRequest(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
{
    static constexpr uint8_t  kEtag4A[4]                      = {0xde, 0xad, 0xbe, 0xef};
    static constexpr uint8_t  kEtag4B[4]                      = {0xca, 0xfe, 0xba, 0xbe};
    static constexpr uint8_t  kEtag8[OT_COAP_MAX_ETAG_LENGTH] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    static constexpr uint8_t  kEtag9[9]                       = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09};
    static constexpr uint16_t kFullBlockLength                = 16;
    static constexpr uint16_t kFinalBlockLength               = 12;

    Instance               &instance = *static_cast<Instance *>(aContext);
    Coap::Message          &request  = AsCoapMessage(aMessage);
    OwnedPtr<Coap::Message> response;
    Coap::BlockInfo         requestBlockInfo;
    Coap::BlockInfo         responseBlockInfo;
    uint8_t                 payload[kFullBlockLength];
    uint16_t                payloadLength;
    uint32_t                blockNum;
    bool                    moreBlocks;

    sEtagServerRequests++;

    VerifyOrQuit(request.ReadCode() == Coap::kCodeGet);
    SuccessOrQuit(request.ReadBlockOptionValues(Coap::kOptionBlock2, requestBlockInfo));
    VerifyOrQuit(requestBlockInfo.mBlockSzx == Coap::kBlockSzx16);

    blockNum      = requestBlockInfo.mBlockNumber;
    moreBlocks    = (blockNum < 2);
    payloadLength = moreBlocks ? kFullBlockLength : kFinalBlockLength;

    SuccessOrQuit(instance.Get<Coap::ApplicationCoap>().NewMessage(response));
    SuccessOrQuit(response->InitAsResponse(Coap::kTypeAck, Coap::kCodeContent, request));

    switch (sEtagScenario)
    {
    case kEtagMatching4Bytes:
        SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag4A), kEtag4A));
        break;

    case kEtagMatching8Bytes:
        SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag8), kEtag8));
        break;

    case kEtagMismatchOnMiddleBlock:
        if (blockNum == 0)
        {
            SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag4A), kEtag4A));
        }
        else
        {
            SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag4B), kEtag4B));
        }
        break;

    case kEtagMismatchOnFinalBlock:
        if (blockNum < 2)
        {
            SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag4A), kEtag4A));
        }
        else
        {
            SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag4B), kEtag4B));
        }
        break;

    case kEtagLengthChangeMidway:
        if (blockNum == 0)
        {
            SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag4A), kEtag4A));
        }
        else
        {
            SuccessOrQuit(response->AppendOption(Coap::kOptionETag, 2, kEtag4A));
        }
        break;

    case kEtagOmittedOnLaterBlock:
        if (blockNum == 0)
        {
            SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag4A), kEtag4A));
        }
        break;

    case kEtagAddedOnLaterBlock:
        if (blockNum > 0)
        {
            SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag4A), kEtag4A));
        }
        break;

    case kEtagZeroLength:
        SuccessOrQuit(response->AppendOption(Coap::kOptionETag, 0, kEtag4A));
        break;

    case kEtagTooLong:
        SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag9), kEtag9));
        break;

    case kEtagDuplicateOptions:
        SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag4A), kEtag4A));
        SuccessOrQuit(response->AppendOption(Coap::kOptionETag, sizeof(kEtag4A), kEtag4A));
        break;
    }

    responseBlockInfo.mBlockNumber = blockNum;
    responseBlockInfo.mBlockSzx    = Coap::kBlockSzx16;
    responseBlockInfo.mMoreBlocks  = moreBlocks;
    SuccessOrQuit(response->AppendBlockOption(Coap::kOptionBlock2, responseBlockInfo));

    memset(payload, static_cast<uint8_t>(0xa0 + blockNum), payloadLength);
    SuccessOrQuit(response->AppendPayloadMarker());
    SuccessOrQuit(response->AppendBytes(payload, payloadLength));

    SuccessOrQuit(
        instance.Get<Coap::ApplicationCoap>().SendMessage(response.PassOwnership(), AsCoreType(aMessageInfo)));
}

static otError HandleEtagBlockReceive(void          *aContext,
                                      const uint8_t *aBlock,
                                      uint32_t       aPosition,
                                      uint16_t       aBlockLength,
                                      bool           aMore,
                                      uint32_t       aTotalLength)
{
    OT_UNUSED_VARIABLE(aMore);
    OT_UNUSED_VARIABLE(aTotalLength);

    EtagClientContext &context     = *static_cast<EtagClientContext *>(aContext);
    uint8_t            expectedVal = static_cast<uint8_t>(0xa0 + (aPosition / 16));

    VerifyOrQuit(aPosition == context.mExpectedNextPosition);

    for (uint16_t i = 0; i < aBlockLength; i++)
    {
        VerifyOrQuit(aBlock[i] == expectedVal);
    }

    context.mBlocksReceived++;
    context.mTotalBytesReceived += aBlockLength;
    context.mExpectedNextPosition += aBlockLength;

    return OT_ERROR_NONE;
}

static void HandleEtagResponse(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo, otError aResult)
{
    OT_UNUSED_VARIABLE(aMessage);
    OT_UNUSED_VARIABLE(aMessageInfo);

    EtagClientContext &context = *static_cast<EtagClientContext *>(aContext);

    context.mResponseCount++;
    context.mResult = aResult;
}

static void RunEtagTransferCase(Core        &aNexus,
                                Node        &aClient,
                                Node        &aServer,
                                EtagScenario aScenario,
                                uint32_t     aStartBlockNum,
                                otError      aExpectedResult,
                                uint16_t     aExpectedServerRequests,
                                uint16_t     aExpectedBlocksReceived,
                                uint32_t     aExpectedTotalBytes)
{
    EtagClientContext  context;
    otMessage         *request = nullptr;
    Ip6::MessageInfo   messageInfo;
    MessageQueue::Info queueInfo;

    ClearAllBytes(context);
    context.mResult               = OT_ERROR_FAILED;
    context.mExpectedNextPosition = aStartBlockNum * 16;

    sEtagScenario       = aScenario;
    sEtagServerRequests = 0;

    request = otCoapNewMessage(&aClient.GetInstance(), nullptr);
    VerifyOrQuit(request != nullptr);
    SuccessOrQuit(otCoapMessageInit(request, OT_COAP_TYPE_CONFIRMABLE, OT_COAP_CODE_GET));
    otCoapMessageGenerateToken(request, OT_COAP_DEFAULT_TOKEN_LENGTH);
    SuccessOrQuit(otCoapMessageAppendUriPathOptions(request, "etag"));
    SuccessOrQuit(otCoapMessageAppendBlock2Option(request, aStartBlockNum, false, OT_COAP_OPTION_BLOCK_SZX_16));

    messageInfo.SetPeerAddr(aServer.Get<Mle::Mle>().GetMeshLocalEid());
    messageInfo.SetPeerPort(OT_DEFAULT_COAP_PORT);

    SuccessOrQuit(otCoapSendRequestBlockWise(&aClient.GetInstance(), request, &messageInfo, &HandleEtagResponse,
                                             &context, nullptr, &HandleEtagBlockReceive));

    aNexus.AdvanceTime(5 * 1000);

    VerifyOrQuit(context.mResponseCount == 1);
    VerifyOrQuit(context.mResult == aExpectedResult);
    VerifyOrQuit(sEtagServerRequests == aExpectedServerRequests);
    VerifyOrQuit(context.mBlocksReceived == aExpectedBlocksReceived);
    VerifyOrQuit(context.mTotalBytesReceived == aExpectedTotalBytes);

    aClient.Get<Coap::ApplicationCoap>().GetRequestAndCachedResponsesQueueInfo(queueInfo);
    VerifyOrQuit(queueInfo.mNumMessages == 0);
}

void TestCoapBlock2Etag(void)
{
    Core           nexus;
    Node          &leader = nexus.CreateNode();
    Node          &router = nexus.CreateNode();
    Coap::Resource etagResource("etag", &HandleEtagRequest, &leader.GetInstance());

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

    Log("TestCoapBlock2Etag: Form network");
    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(10 * 1000);
    VerifyOrQuit(router.Get<Mle::Mle>().IsChild() || router.Get<Mle::Mle>().IsRouter());

    SuccessOrQuit(leader.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));
    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));

    leader.Get<Coap::ApplicationCoap>().AddResource(etagResource);

    Log("Case 1a: Matching 4-byte ETag across all blocks (0..2)");
    RunEtagTransferCase(nexus, router, leader, kEtagMatching4Bytes, 0, OT_ERROR_NONE, 3, 3, 44);

    Log("Case 1b: Matching 8-byte max-length ETag across all blocks (0..2)");
    RunEtagTransferCase(nexus, router, leader, kEtagMatching8Bytes, 0, OT_ERROR_NONE, 3, 3, 44);

    Log("Case 1c: Matching ETag when starting Block2 transfer at block 1");
    RunEtagTransferCase(nexus, router, leader, kEtagMatching4Bytes, 1, OT_ERROR_NONE, 2, 2, 28);

    Log("Case 2a: Different ETag on intermediate block (M=1) aborts before receive hook");
    RunEtagTransferCase(nexus, router, leader, kEtagMismatchOnMiddleBlock, 0, OT_ERROR_ABORT, 2, 1, 16);

    Log("Case 2b: Different ETag on final block (M=0) aborts before receive hook");
    RunEtagTransferCase(nexus, router, leader, kEtagMismatchOnFinalBlock, 0, OT_ERROR_ABORT, 3, 2, 32);

    Log("Case 2c: Different ETag when starting at block 1 aborts on block 2");
    RunEtagTransferCase(nexus, router, leader, kEtagMismatchOnFinalBlock, 1, OT_ERROR_ABORT, 2, 1, 16);

    Log("Case 2d: ETag length change mid-transfer aborts");
    RunEtagTransferCase(nexus, router, leader, kEtagLengthChangeMidway, 0, OT_ERROR_ABORT, 2, 1, 16);

    Log("Case 3: ETag present on first block and omitted on subsequent block aborts");
    RunEtagTransferCase(nexus, router, leader, kEtagOmittedOnLaterBlock, 0, OT_ERROR_ABORT, 2, 1, 16);

    Log("Case 4: ETag absent on first block and added on subsequent block aborts");
    RunEtagTransferCase(nexus, router, leader, kEtagAddedOnLaterBlock, 0, OT_ERROR_ABORT, 2, 1, 16);

    Log("Case 5a: Invalid 0-byte ETag option aborts");
    RunEtagTransferCase(nexus, router, leader, kEtagZeroLength, 0, OT_ERROR_ABORT, 1, 0, 0);

    Log("Case 5b: Invalid 9-byte (> OT_COAP_MAX_ETAG_LENGTH) ETag option aborts");
    RunEtagTransferCase(nexus, router, leader, kEtagTooLong, 0, OT_ERROR_ABORT, 1, 0, 0);

    Log("Case 5c: Duplicate ETag options in a response aborts");
    RunEtagTransferCase(nexus, router, leader, kEtagDuplicateOptions, 0, OT_ERROR_ABORT, 1, 0, 0);

    leader.Get<Coap::ApplicationCoap>().RemoveResource(etagResource);
    IgnoreError(leader.Get<Coap::ApplicationCoap>().Stop());
    IgnoreError(router.Get<Coap::ApplicationCoap>().Stop());
}

static OwnedPtr<Coap::Message> NewBlock1FirstBlockMessage(Coap::CoapBase &aCoap)
{
    OwnedPtr<Coap::Message> message;
    Coap::BlockInfo         blockInfo;
    uint8_t                 payload[16];

    SuccessOrQuit(aCoap.NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePut));
    SuccessOrQuit(message->AppendUriPathOptions("test"));

    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = true;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock1, blockInfo));

    memset(payload, 0xaa, sizeof(payload));
    SuccessOrQuit(message->AppendPayloadMarker());
    SuccessOrQuit(message->AppendBytes(payload, sizeof(payload)));

    return message;
}

static void SendBlock1FirstBlock(Node &aSender, const Ip6::MessageInfo &aMessageInfo)
{
    OwnedPtr<Coap::Message> message = NewBlock1FirstBlockMessage(aSender.Get<Coap::ApplicationCoap>());

    sRequestHandlerCalled         = false;
    sReceiveHookCalled            = false;
    sReproductionResponseReceived = false;
    sReproductionResponseCode     = OT_COAP_CODE_EMPTY;

    SuccessOrQuit(aSender.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, aMessageInfo, nullptr, &HandleReproductionResponse, nullptr, nullptr, nullptr));
    message.Release();
}

void TestCoapBlockTeardown(void)
{
    Core                    nexus;
    Node                   &leader = nexus.CreateNode();
    Node                   &router = nexus.CreateNode();
    Coap::ResourceBlockWise resource("test", &HandleRequest, &leader.GetInstance(), &ReceiveHook, &TransmitHook);
    OwnedPtr<Coap::Message> message;
    Coap::BlockInfo         blockInfo;
    Ip6::MessageInfo        messageInfo;

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

    Log("TestCoapBlockTeardown: Form network");
    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(10 * 1000);
    VerifyOrQuit(router.Get<Mle::Mle>().IsChild() || router.Get<Mle::Mle>().IsRouter());

    SuccessOrQuit(leader.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));
    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));

    leader.Get<Coap::ApplicationCoap>().AddBlockWiseResource(resource);

    messageInfo.SetPeerAddr(leader.Get<Mle::Mle>().GetMeshLocalEid());
    messageInfo.SetPeerPort(OT_DEFAULT_COAP_PORT);

    // Send only Block1 #0 (M=1).
    SendBlock1FirstBlock(router, messageInfo);
    nexus.AdvanceTime(5 * 1000);

    VerifyOrQuit(sReceiveHookCalled);
    VerifyOrQuit(!sRequestHandlerCalled);
    VerifyOrQuit(sReproductionResponseReceived);
    VerifyOrQuit(sReproductionResponseCode == OT_COAP_CODE_CONTINUE);

    // Stop() and Start() cleanly allow subsequent stateless Block2 requests.
    SuccessOrQuit(leader.Get<Coap::ApplicationCoap>().Stop());
    SuccessOrQuit(leader.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->AppendUriPathOptions("test"));

    blockInfo.mBlockNumber = 1;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

    sReproductionResponseReceived = false;
    sReproductionResponseCode     = OT_COAP_CODE_EMPTY;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &HandleReproductionResponse, nullptr, nullptr, nullptr));
    message.Release();

    nexus.AdvanceTime(5 * 1000);

    VerifyOrQuit(sReproductionResponseReceived);
    VerifyOrQuit(sReproductionResponseCode == OT_COAP_CODE_CONTENT);

    // Start an incomplete Block1 transfer and tear down the nodes without finishing or calling Stop().
    SendBlock1FirstBlock(router, messageInfo);
    nexus.AdvanceTime(5 * 1000);

    VerifyOrQuit(sReceiveHookCalled);
    VerifyOrQuit(!sRequestHandlerCalled);
    VerifyOrQuit(sReproductionResponseReceived);
    VerifyOrQuit(sReproductionResponseCode == OT_COAP_CODE_CONTINUE);

    leader.Get<Coap::ApplicationCoap>().RemoveBlockWiseResource(resource);
}

struct CoapSecureConnectContext
{
    uint32_t mConnectCount;
    uint32_t mDisconnectCount;
};

static void HandleCoapSecureConnect(otCoapSecureConnectEvent aEvent, void *aContext)
{
    CoapSecureConnectContext &context = *static_cast<CoapSecureConnectContext *>(aContext);

    if (aEvent == OT_COAP_SECURE_CONNECTED)
    {
        context.mConnectCount++;
    }
    else
    {
        context.mDisconnectCount++;
    }
}

void TestCoapSecureBlockTeardown(void)
{
    static const uint8_t kPsk[]         = {'p', 's', 'k'};
    static const char    kPskIdentity[] = "pskIdentity";

    CoapSecureConnectContext leaderConnectContext;
    CoapSecureConnectContext routerConnectContext;

    ClearAllBytes(leaderConnectContext);
    ClearAllBytes(routerConnectContext);

    {
        Core                    nexus;
        Node                   &leader = nexus.CreateNode();
        Node                   &router = nexus.CreateNode();
        Coap::ResourceBlockWise resource("test", &HandleRequest, &leader.GetInstance(), &ReceiveHook, &TransmitHook);
        OwnedPtr<Coap::Message> message;
        Ip6::SockAddr           sockAddr;

        nexus.AdvanceTime(0);

        SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

        Log("TestCoapSecureBlockTeardown: Form network");
        leader.Form();
        nexus.AdvanceTime(13 * 1000);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        router.Join(leader);
        nexus.AdvanceTime(10 * 1000);
        VerifyOrQuit(router.Get<Mle::Mle>().IsChild() || router.Get<Mle::Mle>().IsRouter());

        leader.Get<Coap::ApplicationCoapSecure>().SetPreSharedKey(
            kPsk, sizeof(kPsk), reinterpret_cast<const uint8_t *>(kPskIdentity), sizeof(kPskIdentity) - 1);
        leader.Get<Coap::ApplicationCoapSecure>().SetConnectCallback(&HandleCoapSecureConnect, &leaderConnectContext);
        SuccessOrQuit(leader.Get<Coap::ApplicationCoapSecure>().Open(OT_DEFAULT_COAP_SECURE_PORT));
        leader.Get<Coap::ApplicationCoapSecure>().AddBlockWiseResource(resource);

        router.Get<Coap::ApplicationCoapSecure>().SetPreSharedKey(
            kPsk, sizeof(kPsk), reinterpret_cast<const uint8_t *>(kPskIdentity), sizeof(kPskIdentity) - 1);
        router.Get<Coap::ApplicationCoapSecure>().SetConnectCallback(&HandleCoapSecureConnect, &routerConnectContext);
        SuccessOrQuit(router.Get<Coap::ApplicationCoapSecure>().Open(0));

        sockAddr.SetAddress(leader.Get<Mle::Mle>().GetMeshLocalEid());
        sockAddr.SetPort(OT_DEFAULT_COAP_SECURE_PORT);

        SuccessOrQuit(router.Get<Coap::ApplicationCoapSecure>().Connect(sockAddr));
        nexus.AdvanceTime(5 * 1000);

        VerifyOrQuit(leader.Get<Coap::ApplicationCoapSecure>().IsConnected());
        VerifyOrQuit(router.Get<Coap::ApplicationCoapSecure>().IsConnected());
        VerifyOrQuit(leaderConnectContext.mConnectCount == 1);
        VerifyOrQuit(routerConnectContext.mConnectCount == 1);
        VerifyOrQuit(leaderConnectContext.mDisconnectCount == 0);
        VerifyOrQuit(routerConnectContext.mDisconnectCount == 0);

        message = NewBlock1FirstBlockMessage(router.Get<Coap::ApplicationCoapSecure>());

        sRequestHandlerCalled         = false;
        sReceiveHookCalled            = false;
        sReproductionResponseReceived = false;
        sReproductionResponseCode     = OT_COAP_CODE_EMPTY;

        SuccessOrQuit(router.Get<Coap::ApplicationCoapSecure>().SendMessageWithResponseHandlerSeparateParams(
            *message, &HandleReproductionResponse, nullptr, nullptr, nullptr));
        message.Release();

        nexus.AdvanceTime(5 * 1000);

        VerifyOrQuit(sReceiveHookCalled);
        VerifyOrQuit(!sRequestHandlerCalled);
        VerifyOrQuit(sReproductionResponseReceived);
        VerifyOrQuit(sReproductionResponseCode == OT_COAP_CODE_CONTINUE);

        leader.Get<Coap::ApplicationCoapSecure>().RemoveBlockWiseResource(resource);
    }

    VerifyOrQuit(leaderConnectContext.mDisconnectCount == 0);
    VerifyOrQuit(routerConnectContext.mDisconnectCount == 0);
}

struct LinkSecBlockContext
{
    static constexpr uint16_t kMaxPayloadSize = 64;

    Instance *mInstance;
    uint16_t  mResponseCount;
    otError   mResult;
    uint16_t  mRxLength;
    uint16_t  mTxTotalLength;
    uint16_t  mInterceptedCount;
    uint8_t   mRxPayload[kMaxPayloadSize];
    uint8_t   mTxPayload[kMaxPayloadSize];
};

static Error InterceptLinkSecurityDisabled(void *aContext, const Coap::Msg &aRxMsg)
{
    LinkSecBlockContext &context = *static_cast<LinkSecBlockContext *>(aContext);

    VerifyOrQuit(!aRxMsg.mMessage.IsLinkSecurityEnabled());
    context.mInterceptedCount++;
    return kErrorNone;
}

static otError LinkSecReceiveHook(void          *aContext,
                                  const uint8_t *aBlock,
                                  uint32_t       aPosition,
                                  uint16_t       aBlockLength,
                                  bool           aMore,
                                  uint32_t       aTotalLength)
{
    OT_UNUSED_VARIABLE(aMore);
    OT_UNUSED_VARIABLE(aTotalLength);

    LinkSecBlockContext &context = *static_cast<LinkSecBlockContext *>(aContext);

    VerifyOrQuit(aPosition + aBlockLength <= sizeof(context.mRxPayload));
    if (aBlockLength > 0)
    {
        memcpy(&context.mRxPayload[aPosition], aBlock, aBlockLength);
    }

    if (aPosition + aBlockLength > context.mRxLength)
    {
        context.mRxLength = static_cast<uint16_t>(aPosition + aBlockLength);
    }

    return OT_ERROR_NONE;
}

static otError LinkSecTransmitHook(void     *aContext,
                                   uint8_t  *aBlock,
                                   uint32_t  aPosition,
                                   uint16_t *aBlockLength,
                                   bool     *aMore)
{
    LinkSecBlockContext &context = *static_cast<LinkSecBlockContext *>(aContext);

    VerifyOrQuit(aPosition < context.mTxTotalLength);

    if (aPosition + *aBlockLength >= context.mTxTotalLength)
    {
        *aBlockLength = static_cast<uint16_t>(context.mTxTotalLength - aPosition);
        *aMore        = false;
    }
    else
    {
        *aMore = true;
    }

    memcpy(aBlock, &context.mTxPayload[aPosition], *aBlockLength);
    return OT_ERROR_NONE;
}

static void LinkSecResponseHandler(void                *aContext,
                                   otMessage           *aMessage,
                                   const otMessageInfo *aMessageInfo,
                                   otError              aResult)
{
    OT_UNUSED_VARIABLE(aMessage);
    OT_UNUSED_VARIABLE(aMessageInfo);

    LinkSecBlockContext &context = *static_cast<LinkSecBlockContext *>(aContext);

    context.mResponseCount++;
    context.mResult = aResult;
}

static void HandleLinkSecRequest(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
{
    LinkSecBlockContext    &context = *static_cast<LinkSecBlockContext *>(aContext);
    Coap::Message          &request = AsCoapMessage(aMessage);
    Coap::ApplicationCoap  &coap    = context.mInstance->Get<Coap::ApplicationCoap>();
    OwnedPtr<Coap::Message> response;
    Coap::BlockInfo         blockInfo;

    SuccessOrQuit(coap.NewMessage(response));

    if (request.ReadCode() == Coap::kCodeGet)
    {
        SuccessOrQuit(request.ReadBlockOptionValues(Coap::kOptionBlock2, blockInfo));
        SuccessOrQuit(response->InitAsResponse(Coap::kTypeAck, Coap::kCodeContent, request));

        blockInfo.mMoreBlocks =
            (blockInfo.GetBlockOffsetPosition() + blockInfo.GetBlockSize() < context.mTxTotalLength);
        SuccessOrQuit(response->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

        SuccessOrQuit(coap.SendMessageWithResponseHandlerSeparateParams(
            *response, AsCoreType(aMessageInfo), nullptr, nullptr, &LinkSecTransmitHook, nullptr, &context));
        response.Release();
    }
    else
    {
        SuccessOrQuit(response->InitAsResponse(Coap::kTypeAck, Coap::kCodeChanged, request));
        SuccessOrQuit(coap.SendMessage(response.PassOwnership(), AsCoreType(aMessageInfo)));
    }
}

void TestCoapBlockLinkSecurityDisabled(void)
{
    Core                    nexus;
    Node                   &leader = nexus.CreateNode();
    Node                   &router = nexus.CreateNode();
    LinkSecBlockContext     serverContext;
    LinkSecBlockContext     clientContext;
    Coap::ResourceBlockWise resource("sec", &HandleLinkSecRequest, &serverContext, &LinkSecReceiveHook,
                                     &LinkSecTransmitHook);
    OwnedPtr<Coap::Message> message;
    Coap::BlockInfo         blockInfo;
    Ip6::MessageInfo        messageInfo;

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

    Log("TestCoapBlockLinkSecurityDisabled: Form network");
    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(10 * 1000);
    VerifyOrQuit(router.Get<Mle::Mle>().IsChild() || router.Get<Mle::Mle>().IsRouter());

    SuccessOrQuit(leader.Get<Ip6::Filter>().AddUnsecurePort(OT_DEFAULT_COAP_PORT));
    SuccessOrQuit(leader.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));
    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));

    ClearAllBytes(serverContext);
    serverContext.mInstance      = &leader.GetInstance();
    serverContext.mTxTotalLength = 48;
    for (uint16_t i = 0; i < serverContext.mTxTotalLength; i++)
    {
        serverContext.mTxPayload[i] = static_cast<uint8_t>(0x30 + i);
    }

    leader.Get<Coap::ApplicationCoap>().SetInterceptor(&InterceptLinkSecurityDisabled, &serverContext);
    leader.Get<Coap::ApplicationCoap>().AddBlockWiseResource(resource);

    messageInfo.SetPeerAddr(leader.Get<ThreadNetif>().GetLinkLocalAddress());
    messageInfo.SetPeerPort(OT_DEFAULT_COAP_PORT);

    // Block2 GET with link security disabled across all 3 blocks.
    ClearAllBytes(clientContext);
    clientContext.mResult = OT_ERROR_FAILED;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    message->SetLinkSecurityEnabled(false);
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("sec"));

    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &LinkSecResponseHandler, nullptr, &LinkSecReceiveHook, &clientContext));
    message.Release();

    nexus.AdvanceTime(5 * 1000);

    VerifyOrQuit(clientContext.mResponseCount == 1);
    VerifyOrQuit(clientContext.mResult == OT_ERROR_NONE);
    VerifyOrQuit(clientContext.mRxLength == 48);
    VerifyOrQuit(memcmp(clientContext.mRxPayload, serverContext.mTxPayload, 48) == 0);
    VerifyOrQuit(serverContext.mInterceptedCount == 3);

    // Block1 PUT with link security disabled across all 3 blocks.
    ClearAllBytes(clientContext);
    clientContext.mResult        = OT_ERROR_FAILED;
    clientContext.mTxTotalLength = 48;
    for (uint16_t i = 0; i < clientContext.mTxTotalLength; i++)
    {
        clientContext.mTxPayload[i] = static_cast<uint8_t>(0x70 + i);
    }

    serverContext.mInterceptedCount = 0;
    serverContext.mRxLength         = 0;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    message->SetLinkSecurityEnabled(false);
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePut));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("sec"));

    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = true;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock1, blockInfo));

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &LinkSecResponseHandler, &LinkSecTransmitHook, nullptr, &clientContext));
    message.Release();

    nexus.AdvanceTime(5 * 1000);

    VerifyOrQuit(clientContext.mResponseCount == 1);
    VerifyOrQuit(clientContext.mResult == OT_ERROR_NONE);
    VerifyOrQuit(serverContext.mRxLength == 48);
    VerifyOrQuit(memcmp(serverContext.mRxPayload, clientContext.mTxPayload, 48) == 0);
    VerifyOrQuit(serverContext.mInterceptedCount == 3);

    leader.Get<Coap::ApplicationCoap>().SetInterceptor(nullptr, nullptr);
    leader.Get<Coap::ApplicationCoap>().RemoveBlockWiseResource(resource);
    IgnoreError(leader.Get<Coap::ApplicationCoap>().Stop());
    IgnoreError(router.Get<Coap::ApplicationCoap>().Stop());
}

struct ConcurrentBlockContext
{
    static constexpr uint16_t kMaxPayloadSize = 128;

    Instance *mInstance;
    uint16_t  mResponseCount;
    otError   mResult;
    uint8_t   mCode;
    uint16_t  mRxLength;
    uint16_t  mTxTotalLength;
    bool      mRespondWithBlock1AndBlock2;
    uint8_t   mRxPayload[kMaxPayloadSize];
    uint8_t   mTxPayload[kMaxPayloadSize];
};

static otError ConcurrentReceiveHook(void          *aContext,
                                     const uint8_t *aBlock,
                                     uint32_t       aPosition,
                                     uint16_t       aBlockLength,
                                     bool           aMore,
                                     uint32_t       aTotalLength)
{
    OT_UNUSED_VARIABLE(aMore);
    OT_UNUSED_VARIABLE(aTotalLength);

    ConcurrentBlockContext &context = *static_cast<ConcurrentBlockContext *>(aContext);

    VerifyOrQuit(aPosition + aBlockLength <= sizeof(context.mRxPayload));
    if (aBlockLength > 0)
    {
        memcpy(&context.mRxPayload[aPosition], aBlock, aBlockLength);
    }

    if (aPosition + aBlockLength > context.mRxLength)
    {
        context.mRxLength = static_cast<uint16_t>(aPosition + aBlockLength);
    }

    return OT_ERROR_NONE;
}

static otError ConcurrentTransmitHook(void     *aContext,
                                      uint8_t  *aBlock,
                                      uint32_t  aPosition,
                                      uint16_t *aBlockLength,
                                      bool     *aMore)
{
    ConcurrentBlockContext &context = *static_cast<ConcurrentBlockContext *>(aContext);

    VerifyOrQuit(aPosition < context.mTxTotalLength);

    if (aPosition + *aBlockLength >= context.mTxTotalLength)
    {
        *aBlockLength = static_cast<uint16_t>(context.mTxTotalLength - aPosition);
        *aMore        = false;
    }
    else
    {
        *aMore = true;
    }

    memcpy(aBlock, &context.mTxPayload[aPosition], *aBlockLength);
    return OT_ERROR_NONE;
}

static void ConcurrentResponseHandler(void                *aContext,
                                      otMessage           *aMessage,
                                      const otMessageInfo *aMessageInfo,
                                      otError              aResult)
{
    OT_UNUSED_VARIABLE(aMessageInfo);

    ConcurrentBlockContext &context = *static_cast<ConcurrentBlockContext *>(aContext);

    context.mResponseCount++;
    context.mResult = aResult;

    if (aMessage != nullptr)
    {
        context.mCode = otCoapMessageGetCode(aMessage);
    }
}

static void HandleConcurrentRequest(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
{
    ConcurrentBlockContext &context = *static_cast<ConcurrentBlockContext *>(aContext);
    Coap::Message          &request = AsCoapMessage(aMessage);
    Coap::ApplicationCoap  &coap    = context.mInstance->Get<Coap::ApplicationCoap>();
    OwnedPtr<Coap::Message> response;
    Coap::BlockInfo         block1Info;
    Coap::BlockInfo         block2Info;

    SuccessOrQuit(coap.NewMessage(response));

    if (request.ReadCode() == Coap::kCodeGet)
    {
        SuccessOrQuit(request.ReadBlockOptionValues(Coap::kOptionBlock2, block2Info));
        SuccessOrQuit(response->InitAsResponse(Coap::kTypeAck, Coap::kCodeContent, request));

        block2Info.mMoreBlocks =
            (block2Info.GetBlockOffsetPosition() + block2Info.GetBlockSize() < context.mTxTotalLength);
        SuccessOrQuit(response->AppendBlockOption(Coap::kOptionBlock2, block2Info));

        SuccessOrQuit(coap.SendMessageWithResponseHandlerSeparateParams(
            *response, AsCoreType(aMessageInfo), nullptr, nullptr, &ConcurrentTransmitHook, nullptr, &context));
        response.Release();
    }
    else
    {
        SuccessOrQuit(response->InitAsResponse(Coap::kTypeAck, Coap::kCodeChanged, request));

        if (context.mRespondWithBlock1AndBlock2)
        {
            block2Info.mBlockNumber = 0;
            block2Info.mBlockSzx    = Coap::kBlockSzx16;
            block2Info.mMoreBlocks  = (context.mTxTotalLength > block2Info.GetBlockSize());
            SuccessOrQuit(response->AppendBlockOption(Coap::kOptionBlock2, block2Info));
        }

        if (request.ReadBlockOptionValues(Coap::kOptionBlock1, block1Info) == kErrorNone)
        {
            block1Info.mMoreBlocks = false;
            SuccessOrQuit(response->AppendBlockOption(Coap::kOptionBlock1, block1Info));
        }

        if (context.mRespondWithBlock1AndBlock2)
        {
            SuccessOrQuit(coap.SendMessageWithResponseHandlerSeparateParams(
                *response, AsCoreType(aMessageInfo), nullptr, nullptr, &ConcurrentTransmitHook, nullptr, &context));
            response.Release();
        }
        else
        {
            SuccessOrQuit(coap.SendMessage(response.PassOwnership(), AsCoreType(aMessageInfo)));
        }
    }
}

void TestCoapBlock2Concurrent(void)
{
    Core                    nexus;
    Node                   &leader  = nexus.CreateNode();
    Node                   &router1 = nexus.CreateNode();
    Node                   &router2 = nexus.CreateNode();
    ConcurrentBlockContext  serverContext;
    ConcurrentBlockContext  client1Context;
    ConcurrentBlockContext  client2Context;
    Coap::ResourceBlockWise resource("conc", &HandleConcurrentRequest, &serverContext, &ConcurrentReceiveHook,
                                     &ConcurrentTransmitHook);
    OwnedPtr<Coap::Message> message;
    Coap::BlockInfo         blockInfo;
    Ip6::MessageInfo        messageInfo;

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

    Log("TestCoapBlock2Concurrent: Form network");
    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router1.Join(leader);
    router2.Join(leader);
    nexus.AdvanceTime(10 * 1000);
    VerifyOrQuit(router1.Get<Mle::Mle>().IsChild() || router1.Get<Mle::Mle>().IsRouter());
    VerifyOrQuit(router2.Get<Mle::Mle>().IsChild() || router2.Get<Mle::Mle>().IsRouter());

    SuccessOrQuit(leader.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));
    SuccessOrQuit(router1.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));
    SuccessOrQuit(router2.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));

    ClearAllBytes(serverContext);
    serverContext.mInstance      = &leader.GetInstance();
    serverContext.mTxTotalLength = 80;
    for (uint16_t i = 0; i < serverContext.mTxTotalLength; i++)
    {
        serverContext.mTxPayload[i] = static_cast<uint8_t>(i);
    }

    leader.Get<Coap::ApplicationCoap>().AddBlockWiseResource(resource);

    messageInfo.SetPeerAddr(leader.Get<Mle::Mle>().GetMeshLocalEid());
    messageInfo.SetPeerPort(OT_DEFAULT_COAP_PORT);

    // Case 1: Concurrent automatic Block2 GETs from router1 (szx=16) and router2 (szx=32).
    ClearAllBytes(client1Context);
    ClearAllBytes(client2Context);
    client1Context.mResult = OT_ERROR_FAILED;
    client2Context.mResult = OT_ERROR_FAILED;

    SuccessOrQuit(router1.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("conc"));
    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));
    SuccessOrQuit(router1.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &ConcurrentResponseHandler, nullptr, &ConcurrentReceiveHook, &client1Context));
    message.Release();

    SuccessOrQuit(router2.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("conc"));
    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx32;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));
    SuccessOrQuit(router2.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &ConcurrentResponseHandler, nullptr, &ConcurrentReceiveHook, &client2Context));
    message.Release();

    nexus.AdvanceTime(5 * 1000);

    VerifyOrQuit(client1Context.mResponseCount == 1);
    VerifyOrQuit(client1Context.mResult == OT_ERROR_NONE);
    VerifyOrQuit(client1Context.mRxLength == 80);
    VerifyOrQuit(memcmp(client1Context.mRxPayload, serverContext.mTxPayload, 80) == 0);

    VerifyOrQuit(client2Context.mResponseCount == 1);
    VerifyOrQuit(client2Context.mResult == OT_ERROR_NONE);
    VerifyOrQuit(client2Context.mRxLength == 80);
    VerifyOrQuit(memcmp(client2Context.mRxPayload, serverContext.mTxPayload, 80) == 0);

    // Case 2: Client B fetches Block2 #0, Client A completes an entire Block1 PUT, and Client B
    // then resumes Block2 from block 1.
    ClearAllBytes(client2Context);
    client2Context.mResult = OT_ERROR_FAILED;

    SuccessOrQuit(router2.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("conc"));
    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx32;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));
    SuccessOrQuit(router2.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &ConcurrentResponseHandler, nullptr, nullptr, &client2Context));
    message.Release();

    nexus.AdvanceTime(1 * 1000);
    VerifyOrQuit(client2Context.mResponseCount == 1);
    VerifyOrQuit(client2Context.mCode == Coap::kCodeContent);

    ClearAllBytes(client1Context);
    client1Context.mResult        = OT_ERROR_FAILED;
    client1Context.mTxTotalLength = 32;
    for (uint16_t i = 0; i < client1Context.mTxTotalLength; i++)
    {
        client1Context.mTxPayload[i] = static_cast<uint8_t>(0xa0 + i);
    }

    SuccessOrQuit(router1.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePut));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("conc"));
    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = true;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock1, blockInfo));
    SuccessOrQuit(router1.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &ConcurrentResponseHandler, &ConcurrentTransmitHook, nullptr, &client1Context));
    message.Release();

    nexus.AdvanceTime(5 * 1000);
    VerifyOrQuit(client1Context.mResponseCount == 1);
    VerifyOrQuit(client1Context.mResult == OT_ERROR_NONE);
    VerifyOrQuit(serverContext.mRxLength == 32);

    ClearAllBytes(client2Context);
    client2Context.mResult = OT_ERROR_FAILED;

    SuccessOrQuit(router2.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("conc"));
    blockInfo.mBlockNumber = 1;
    blockInfo.mBlockSzx    = Coap::kBlockSzx32;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));
    SuccessOrQuit(router2.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &ConcurrentResponseHandler, nullptr, &ConcurrentReceiveHook, &client2Context));
    message.Release();

    nexus.AdvanceTime(5 * 1000);
    VerifyOrQuit(client2Context.mResponseCount == 1);
    VerifyOrQuit(client2Context.mResult == OT_ERROR_NONE);
    VerifyOrQuit(client2Context.mRxLength == 80);
    VerifyOrQuit(memcmp(&client2Context.mRxPayload[32], &serverContext.mTxPayload[32], 48) == 0);

    // Case 3: Combined Block1 + Block2 transfer.
    serverContext.mRespondWithBlock1AndBlock2 = true;
    serverContext.mRxLength                   = 0;
    ClearAllBytes(serverContext.mRxPayload);

    ClearAllBytes(client1Context);
    client1Context.mResult        = OT_ERROR_FAILED;
    client1Context.mTxTotalLength = 32;
    for (uint16_t i = 0; i < client1Context.mTxTotalLength; i++)
    {
        client1Context.mTxPayload[i] = static_cast<uint8_t>(0x50 + i);
    }

    SuccessOrQuit(router1.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePost));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("conc"));
    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = true;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock1, blockInfo));
    SuccessOrQuit(router1.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &ConcurrentResponseHandler, &ConcurrentTransmitHook, &ConcurrentReceiveHook,
        &client1Context));
    message.Release();

    nexus.AdvanceTime(5 * 1000);
    VerifyOrQuit(client1Context.mResult == OT_ERROR_NONE);
    VerifyOrQuit(serverContext.mRxLength == 32);
    VerifyOrQuit(memcmp(serverContext.mRxPayload, client1Context.mTxPayload, 32) == 0);
    VerifyOrQuit(client1Context.mRxLength == 80);
    VerifyOrQuit(memcmp(client1Context.mRxPayload, serverContext.mTxPayload, 80) == 0);

    leader.Get<Coap::ApplicationCoap>().RemoveBlockWiseResource(resource);
    IgnoreError(leader.Get<Coap::ApplicationCoap>().Stop());
    IgnoreError(router1.Get<Coap::ApplicationCoap>().Stop());
    IgnoreError(router2.Get<Coap::ApplicationCoap>().Stop());
}

struct EmptyBlockContext
{
    static constexpr uint16_t kMaxPayloadSize = 64;

    Instance *mInstance;
    uint16_t  mResponseCount;
    otError   mResult;
    uint8_t   mCode;
    uint16_t  mRxLength;
    uint16_t  mLastRxBlockLength;
    uint16_t  mTxTotalLength;
    uint16_t  mRxHooksCalled;
    uint16_t  mTxHooksCalled;
    bool      mForceMoreOnFirstBlock;
    bool      mOversizeSecondBlock;
    uint8_t   mRxPayload[kMaxPayloadSize];
    uint8_t   mTxPayload[kMaxPayloadSize];
};

static otError EmptyBlockReceiveHook(void          *aContext,
                                     const uint8_t *aBlock,
                                     uint32_t       aPosition,
                                     uint16_t       aBlockLength,
                                     bool           aMore,
                                     uint32_t       aTotalLength)
{
    OT_UNUSED_VARIABLE(aMore);
    OT_UNUSED_VARIABLE(aTotalLength);

    EmptyBlockContext &context = *static_cast<EmptyBlockContext *>(aContext);

    VerifyOrQuit(aPosition + aBlockLength <= sizeof(context.mRxPayload));
    if (aBlockLength > 0)
    {
        memcpy(&context.mRxPayload[aPosition], aBlock, aBlockLength);
    }

    if (aPosition + aBlockLength > context.mRxLength)
    {
        context.mRxLength = static_cast<uint16_t>(aPosition + aBlockLength);
    }

    context.mLastRxBlockLength = aBlockLength;
    context.mRxHooksCalled++;
    return OT_ERROR_NONE;
}

static otError EmptyBlockTransmitHook(void     *aContext,
                                      uint8_t  *aBlock,
                                      uint32_t  aPosition,
                                      uint16_t *aBlockLength,
                                      bool     *aMore)
{
    EmptyBlockContext &context = *static_cast<EmptyBlockContext *>(aContext);

    VerifyOrQuit(aPosition <= context.mTxTotalLength);

    if ((aPosition > 0) && context.mOversizeSecondBlock)
    {
        *aBlockLength = static_cast<uint16_t>(*aBlockLength * 2);
        *aMore        = true;
        context.mTxHooksCalled++;
        return OT_ERROR_NONE;
    }

    if (aPosition == context.mTxTotalLength)
    {
        *aBlockLength = 0;
        *aMore        = false;
    }
    else if (aPosition + *aBlockLength >= context.mTxTotalLength)
    {
        *aBlockLength = static_cast<uint16_t>(context.mTxTotalLength - aPosition);
        *aMore        = (aPosition == 0) && context.mForceMoreOnFirstBlock;
    }
    else
    {
        *aMore = true;
    }

    if (*aBlockLength > 0)
    {
        memcpy(aBlock, &context.mTxPayload[aPosition], *aBlockLength);
    }

    context.mTxHooksCalled++;
    return OT_ERROR_NONE;
}

static void EmptyBlockResponseHandler(void                *aContext,
                                      otMessage           *aMessage,
                                      const otMessageInfo *aMessageInfo,
                                      otError              aResult)
{
    OT_UNUSED_VARIABLE(aMessageInfo);

    EmptyBlockContext &context = *static_cast<EmptyBlockContext *>(aContext);

    context.mResponseCount++;
    context.mResult = aResult;

    if (aMessage != nullptr)
    {
        context.mCode = otCoapMessageGetCode(aMessage);
    }
}

static void HandleEmptyBlockRequest(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
{
    EmptyBlockContext      &context = *static_cast<EmptyBlockContext *>(aContext);
    Coap::Message          &request = AsCoapMessage(aMessage);
    Coap::ApplicationCoap  &coap    = context.mInstance->Get<Coap::ApplicationCoap>();
    OwnedPtr<Coap::Message> response;
    Coap::BlockInfo         blockInfo;

    SuccessOrQuit(coap.NewMessage(response));

    if (request.ReadCode() == Coap::kCodeGet)
    {
        SuccessOrQuit(request.ReadBlockOptionValues(Coap::kOptionBlock2, blockInfo));
        SuccessOrQuit(response->InitAsResponse(Coap::kTypeAck, Coap::kCodeContent, request));

        blockInfo.mMoreBlocks =
            context.mForceMoreOnFirstBlock ||
            (blockInfo.GetBlockOffsetPosition() + blockInfo.GetBlockSize() < context.mTxTotalLength);
        SuccessOrQuit(response->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

        SuccessOrQuit(coap.SendMessageWithResponseHandlerSeparateParams(
            *response, AsCoreType(aMessageInfo), nullptr, nullptr, &EmptyBlockTransmitHook, nullptr, &context));
        response.Release();
    }
    else
    {
        SuccessOrQuit(response->InitAsResponse(Coap::kTypeAck, Coap::kCodeChanged, request));
        SuccessOrQuit(coap.SendMessage(response.PassOwnership(), AsCoreType(aMessageInfo)));
    }
}

void TestCoapBlockEmptyPayload(void)
{
    Core                    nexus;
    Node                   &leader = nexus.CreateNode();
    Node                   &router = nexus.CreateNode();
    EmptyBlockContext       serverContext;
    EmptyBlockContext       clientContext;
    Coap::ResourceBlockWise resource("empty", &HandleEmptyBlockRequest, &serverContext, &EmptyBlockReceiveHook,
                                     &EmptyBlockTransmitHook);
    OwnedPtr<Coap::Message> message;
    Coap::BlockInfo         blockInfo;
    Ip6::MessageInfo        messageInfo;

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

    Log("TestCoapBlockEmptyPayload: Form network");
    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(10 * 1000);
    VerifyOrQuit(router.Get<Mle::Mle>().IsChild() || router.Get<Mle::Mle>().IsRouter());

    SuccessOrQuit(leader.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));
    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().Start(OT_DEFAULT_COAP_PORT));

    ClearAllBytes(serverContext);
    serverContext.mInstance      = &leader.GetInstance();
    serverContext.mTxTotalLength = 0;

    leader.Get<Coap::ApplicationCoap>().AddBlockWiseResource(resource);

    messageInfo.SetPeerAddr(leader.Get<Mle::Mle>().GetMeshLocalEid());
    messageInfo.SetPeerPort(OT_DEFAULT_COAP_PORT);

    // Block1 PUT with 0-byte payload from ProcessBlockwiseSend().
    ClearAllBytes(clientContext);
    clientContext.mResult        = OT_ERROR_FAILED;
    clientContext.mTxTotalLength = 0;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePut));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("empty"));
    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock1, blockInfo));

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &EmptyBlockResponseHandler, &EmptyBlockTransmitHook, nullptr, &clientContext));
    message.Release();

    nexus.AdvanceTime(5 * 1000);
    VerifyOrQuit(clientContext.mResponseCount == 1);
    VerifyOrQuit(clientContext.mResult == OT_ERROR_NONE);
    VerifyOrQuit(clientContext.mCode == Coap::kCodeChanged);
    VerifyOrQuit(clientContext.mTxHooksCalled == 1);
    VerifyOrQuit(serverContext.mRxHooksCalled == 1);
    VerifyOrQuit(serverContext.mRxLength == 0);

    // Block2 GET with 0-byte payload at block 0 from ProcessBlockwiseSend().
    ClearAllBytes(clientContext);
    clientContext.mResult = OT_ERROR_FAILED;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("empty"));
    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &EmptyBlockResponseHandler, nullptr, &EmptyBlockReceiveHook, &clientContext));
    message.Release();

    nexus.AdvanceTime(5 * 1000);
    VerifyOrQuit(clientContext.mResponseCount == 1);
    VerifyOrQuit(clientContext.mResult == OT_ERROR_NONE);
    VerifyOrQuit(clientContext.mCode == Coap::kCodeContent);
    VerifyOrQuit(serverContext.mTxHooksCalled == 1);
    VerifyOrQuit(clientContext.mRxHooksCalled == 1);
    VerifyOrQuit(clientContext.mLastRxBlockLength == 0);

    // Block2 GET with 16-byte block 0 (M=1) and 0-byte final block 1 from ProcessBlock2Request().
    serverContext.mTxTotalLength         = 16;
    serverContext.mForceMoreOnFirstBlock = true;
    serverContext.mTxHooksCalled         = 0;
    for (uint16_t i = 0; i < serverContext.mTxTotalLength; i++)
    {
        serverContext.mTxPayload[i] = static_cast<uint8_t>(0x40 + i);
    }

    ClearAllBytes(clientContext);
    clientContext.mResult = OT_ERROR_FAILED;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("empty"));
    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &EmptyBlockResponseHandler, nullptr, &EmptyBlockReceiveHook, &clientContext));
    message.Release();

    nexus.AdvanceTime(5 * 1000);
    VerifyOrQuit(clientContext.mResponseCount == 1);
    VerifyOrQuit(clientContext.mResult == OT_ERROR_NONE);
    VerifyOrQuit(clientContext.mCode == Coap::kCodeContent);
    VerifyOrQuit(serverContext.mTxHooksCalled == 2);
    VerifyOrQuit(clientContext.mRxHooksCalled == 2);
    VerifyOrQuit(clientContext.mRxLength == 16);
    VerifyOrQuit(clientContext.mLastRxBlockLength == 0);
    VerifyOrQuit(memcmp(clientContext.mRxPayload, serverContext.mTxPayload, 16) == 0);

    // Block1 PUT with 16-byte block 0 (M=1) and 0-byte block 1 from SendNextBlock1Request().
    serverContext.mRxLength      = 0;
    serverContext.mRxHooksCalled = 0;

    ClearAllBytes(clientContext);
    clientContext.mResult                = OT_ERROR_FAILED;
    clientContext.mTxTotalLength         = 16;
    clientContext.mForceMoreOnFirstBlock = true;
    for (uint16_t i = 0; i < clientContext.mTxTotalLength; i++)
    {
        clientContext.mTxPayload[i] = static_cast<uint8_t>(0x20 + i);
    }

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodePut));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("empty"));
    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = true;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock1, blockInfo));

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &EmptyBlockResponseHandler, &EmptyBlockTransmitHook, nullptr, &clientContext));
    message.Release();

    nexus.AdvanceTime(5 * 1000);
    VerifyOrQuit(clientContext.mResponseCount == 1);
    VerifyOrQuit(clientContext.mResult == OT_ERROR_NONE);
    VerifyOrQuit(clientContext.mCode == Coap::kCodeChanged);
    VerifyOrQuit(clientContext.mTxHooksCalled == 2);
    VerifyOrQuit(serverContext.mRxHooksCalled == 2);
    VerifyOrQuit(serverContext.mRxLength == 16);
    VerifyOrQuit(serverContext.mLastRxBlockLength == 0);
    VerifyOrQuit(memcmp(serverContext.mRxPayload, clientContext.mTxPayload, 16) == 0);

    // Block2 GET where ProcessBlock2Request() receives an oversized blockSize with mMoreBlocks == true.
    serverContext.mTxTotalLength         = 16;
    serverContext.mForceMoreOnFirstBlock = true;
    serverContext.mOversizeSecondBlock   = true;
    serverContext.mTxHooksCalled         = 0;

    ClearAllBytes(clientContext);
    clientContext.mResult = OT_ERROR_FAILED;

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().NewMessage(message));
    SuccessOrQuit(message->Init(Coap::kTypeConfirmable, Coap::kCodeGet));
    SuccessOrQuit(message->WriteRandomToken(Coap::Token::kDefaultLength));
    SuccessOrQuit(message->AppendUriPathOptions("empty"));
    blockInfo.mBlockNumber = 0;
    blockInfo.mBlockSzx    = Coap::kBlockSzx16;
    blockInfo.mMoreBlocks  = false;
    SuccessOrQuit(message->AppendBlockOption(Coap::kOptionBlock2, blockInfo));

    SuccessOrQuit(router.Get<Coap::ApplicationCoap>().SendMessageWithResponseHandlerSeparateParams(
        *message, messageInfo, nullptr, &EmptyBlockResponseHandler, nullptr, &EmptyBlockReceiveHook, &clientContext));
    message.Release();

    nexus.AdvanceTime(5 * 1000);
    VerifyOrQuit(clientContext.mResponseCount == 1);
    VerifyOrQuit(clientContext.mResult == OT_ERROR_NONE);
    VerifyOrQuit(clientContext.mCode == Coap::kCodeInternalError);
    VerifyOrQuit(serverContext.mTxHooksCalled == 2);

    leader.Get<Coap::ApplicationCoap>().RemoveBlockWiseResource(resource);
    IgnoreError(leader.Get<Coap::ApplicationCoap>().Stop());
    IgnoreError(router.Get<Coap::ApplicationCoap>().Stop());
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestCoapBlock();
    ot::Nexus::TestCoapBlock2Etag();
    ot::Nexus::TestCoapBlockTeardown();
    ot::Nexus::TestCoapSecureBlockTeardown();
    ot::Nexus::TestCoapBlockLinkSecurityDisabled();
    ot::Nexus::TestCoapBlock2Concurrent();
    ot::Nexus::TestCoapBlockEmptyPayload();
    printf("All tests passed\n");
    return 0;
}
