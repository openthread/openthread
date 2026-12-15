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

#include <stdio.h>

#include "meshcop/commissioner.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kMaxFormWaitSec     = 15;
static constexpr uint32_t kMaxRouterWaitSec   = 200;
static constexpr uint32_t kMaxPetitionWaitSec = 10;
static constexpr uint32_t kResponseStepMs     = 10;
static constexpr uint32_t kMaxResponseSteps   = 50;
static constexpr uint32_t kScanCompleteTime   = 3000;
static constexpr uint32_t kConflictWaitStepMs = 100;
static constexpr uint32_t kMaxConflictSteps   = 50;

static constexpr uint8_t  kPrimaryChannel   = 11;
static constexpr uint8_t  kSecondaryChannel = 20;
static constexpr uint8_t  kUnusedChannel    = 15;
static constexpr uint16_t kPanId            = 0x1234;
static constexpr uint16_t kOtherPanId       = 0x5678;

static constexpr uint32_t kSecondaryChannelMask = 1U << kSecondaryChannel;
static constexpr uint32_t kUnusedChannelMask    = 1U << kUnusedChannel;

struct ResponseContext
{
    Coap::Code mExpectedCode;
    bool       mReceived;
};

struct ConflictContext
{
    uint32_t mCount;
    uint16_t mPanId;
    uint32_t mChannelMask;
};

static void HandleResponse(void *aContext, Coap::Msg *aMsg, Error aError)
{
    ResponseContext &context = *static_cast<ResponseContext *>(aContext);

    SuccessOrQuit(aError);
    VerifyOrQuit(aMsg != nullptr);
    VerifyOrQuit(aMsg->mMessage.ReadCode() == context.mExpectedCode);
    context.mReceived = true;
}

static void HandlePanIdConflict(uint16_t aPanId, uint32_t aChannelMask, void *aContext)
{
    ConflictContext &context = *static_cast<ConflictContext *>(aContext);

    context.mCount++;
    context.mPanId       = aPanId;
    context.mChannelMask = aChannelMask;
}

static void FormNetwork(Node &aNode, uint16_t aPanId, uint8_t aChannel)
{
    MeshCoP::Dataset::Info datasetInfo;

    SuccessOrQuit(datasetInfo.GenerateRandom(aNode.GetInstance()));
    datasetInfo.Set<MeshCoP::Dataset::kPanId>(aPanId);
    datasetInfo.Set<MeshCoP::Dataset::kChannel>(aChannel);
    aNode.Get<MeshCoP::ActiveDatasetManager>().SaveLocal(datasetInfo);

    aNode.Get<ThreadNetif>().Up();
    SuccessOrQuit(aNode.Get<Mle::Mle>().Start());

    for (uint32_t sec = 0; (sec < kMaxFormWaitSec) && !aNode.Get<Mle::Mle>().IsLeader(); sec++)
    {
        Core::Get().AdvanceTime(1000);
    }

    VerifyOrQuit(aNode.Get<Mle::Mle>().IsLeader());
}

static void SendPanIdQueryRequest(Node      &aSender,
                                  Node      &aReceiver,
                                  uint16_t   aPanId,
                                  uint32_t   aChannelMask,
                                  Coap::Code aExpectedCode)
{
    Tmf::Agent             &agent = aSender.Get<Tmf::Agent>();
    OwnedPtr<Coap::Message> message(agent.AllocateAndInitPriorityConfirmablePostMessage(kUriPanIdQuery));
    ResponseContext         context = {aExpectedCode, false};

    VerifyOrQuit(message != nullptr);
    SuccessOrQuit(
        Tlv::Append<MeshCoP::CommissionerSessionIdTlv>(*message, aSender.Get<MeshCoP::Commissioner>().GetSessionId()));
    SuccessOrQuit(MeshCoP::ChannelMaskTlv::AppendTo(*message, aChannelMask));
    SuccessOrQuit(Tlv::Append<MeshCoP::PanIdTlv>(*message, aPanId));
    SuccessOrQuit(agent.SendMessageTo(message.PassOwnership(), aReceiver.Get<Mle::Mle>().GetMeshLocalRloc(),
                                      HandleResponse, &context));

    for (uint32_t step = 0; (step < kMaxResponseSteps) && !context.mReceived; step++)
    {
        Core::Get().AdvanceTime(kResponseStepMs);
    }

    VerifyOrQuit(context.mReceived);
}

void TestPanIdQuery(void)
{
    Core            nexus;
    Node           &leader          = nexus.CreateNode();
    Node           &router          = nexus.CreateNode();
    Node           &otherLeader     = nexus.CreateNode();
    ConflictContext conflictContext = {0, 0, 0};

    leader.SetName("LEADER");
    router.SetName("ROUTER");
    otherLeader.SetName("OTHER_LEADER");

    nexus.AdvanceTime(0);
    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    AllowLinkBetween(leader, router);
    AllowLinkBetween(router, otherLeader);

    Log("Form primary network and start commissioner on leader");
    FormNetwork(leader, kPanId, kPrimaryChannel);

    router.Join(leader);

    for (uint32_t sec = 0; (sec < kMaxRouterWaitSec) && !router.Get<Mle::Mle>().IsRouter(); sec++)
    {
        nexus.AdvanceTime(1000);
    }

    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    SuccessOrQuit(leader.Get<MeshCoP::Commissioner>().Start(nullptr, nullptr, nullptr));

    for (uint32_t sec = 0; (sec < kMaxPetitionWaitSec) && !leader.Get<MeshCoP::Commissioner>().IsActive(); sec++)
    {
        nexus.AdvanceTime(1000);
    }

    VerifyOrQuit(leader.Get<MeshCoP::Commissioner>().IsActive());

    Log("Form conflicting network on secondary channel with the same PAN ID");
    FormNetwork(otherLeader, kPanId, kSecondaryChannel);

    Log("Send clean PAN ID query (non-matching beacon) and verify no conflict");
    SuccessOrQuit(leader.Get<MeshCoP::Commissioner>().SendPanIdQuery(kOtherPanId, kSecondaryChannelMask,
                                                                     router.Get<Mle::Mle>().GetMeshLocalRloc(),
                                                                     HandlePanIdConflict, &conflictContext));
    nexus.AdvanceTime(kScanCompleteTime);
    VerifyOrQuit(conflictContext.mCount == 0);

    Log("Send clean PAN ID query (empty channel) and reject duplicate while busy");
    SendPanIdQueryRequest(leader, router, kPanId, kUnusedChannelMask, Coap::kCodeChanged);
    // Query is still in its scan delay window; a duplicate query must be rejected as busy.
    SendPanIdQueryRequest(leader, router, kPanId, kSecondaryChannelMask, Coap::kCodeServiceUnavailable);
    nexus.AdvanceTime(kScanCompleteTime);
    VerifyOrQuit(conflictContext.mCount == 0);

    Log("Send conflicting PAN ID query and verify conflict notification");
    SuccessOrQuit(leader.Get<MeshCoP::Commissioner>().SendPanIdQuery(kPanId, kSecondaryChannelMask,
                                                                     router.Get<Mle::Mle>().GetMeshLocalRloc(),
                                                                     HandlePanIdConflict, &conflictContext));

    for (uint32_t step = 0; (step < kMaxConflictSteps) && (conflictContext.mCount == 0); step++)
    {
        nexus.AdvanceTime(kConflictWaitStepMs);
    }

    VerifyOrQuit(conflictContext.mCount == 1);
    VerifyOrQuit(conflictContext.mPanId == kPanId);
    VerifyOrQuit(conflictContext.mChannelMask == kSecondaryChannelMask);

    Log("Verify subsequent query is accepted after conflict scan completes");
    SendPanIdQueryRequest(leader, router, kPanId, kUnusedChannelMask, Coap::kCodeChanged);
    nexus.AdvanceTime(kScanCompleteTime);
    VerifyOrQuit(conflictContext.mCount == 1);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestPanIdQuery();
    printf("All tests passed\n");
    return 0;
}
