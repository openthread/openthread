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
#include "meshcop/meshcop_tlvs.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "utils/channel_monitor.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormNetworkTime = 13 * 1000;
static constexpr uint32_t kJoinTime        = 10 * 1000;
static constexpr uint32_t kPetitionTime    = 5 * 1000;
static constexpr uint32_t kResponseTime    = 5 * 1000;
static constexpr uint32_t kAckWaitTime     = 200;

static constexpr uint8_t  kPrimaryChannel   = 11;
static constexpr uint8_t  kSecondaryChannel = 20;
static constexpr uint16_t kPanId            = 0x1234;
static constexpr uint32_t kAllChannelsMask  = 0x07fff800;

struct PanIdConflictContext
{
    void Clear(void)
    {
        mCount       = 0;
        mPanId       = 0;
        mChannelMask = 0;
    }

    uint16_t mCount;
    uint16_t mPanId;
    uint32_t mChannelMask;
};

struct EnergyReportContext
{
    void Clear(void)
    {
        mCount            = 0;
        mChannelMask      = 0;
        mEnergyListLength = 0;
    }

    uint16_t mCount;
    uint32_t mChannelMask;
    uint8_t  mEnergyListLength;
};

struct CoapResponseContext
{
    Coap::Code mExpectedCode;
    bool       mReceived;
};

static void HandlePanIdConflict(uint16_t aPanId, uint32_t aChannelMask, void *aContext)
{
    PanIdConflictContext &context = *static_cast<PanIdConflictContext *>(aContext);

    context.mCount++;
    context.mPanId       = aPanId;
    context.mChannelMask = aChannelMask;
}

static void HandleEnergyReport(uint32_t       aChannelMask,
                               const uint8_t *aEnergyList,
                               uint8_t        aEnergyListLength,
                               void          *aContext)
{
    OT_UNUSED_VARIABLE(aEnergyList);

    EnergyReportContext &context = *static_cast<EnergyReportContext *>(aContext);

    context.mCount++;
    context.mChannelMask      = aChannelMask;
    context.mEnergyListLength = aEnergyListLength;
}

static void HandleCoapResponse(void *aContext, Coap::Msg *aMsg, Error aError)
{
    CoapResponseContext &context = *static_cast<CoapResponseContext *>(aContext);

    SuccessOrQuit(aError);
    VerifyOrQuit(aMsg != nullptr);
    VerifyOrQuit(aMsg->mMessage.ReadCode() == context.mExpectedCode);
    context.mReceived = true;
}

static void HandleLinkEnergyScanResult(Mac::EnergyScanResult *aResult, void *aContext)
{
    bool &scanDone = *static_cast<bool *>(aContext);

    if (aResult == nullptr)
    {
        scanDone = true;
    }
}

static void SendRawEnergyScanExpectCode(Node      &aCommissioner,
                                        Node      &aTarget,
                                        uint32_t   aChannelMask,
                                        uint8_t    aCount,
                                        uint16_t   aPeriod,
                                        uint16_t   aScanDuration,
                                        Coap::Code aExpectedCode)
{
    Tmf::Agent             &agent = aCommissioner.Get<Tmf::Agent>();
    OwnedPtr<Coap::Message> message(agent.AllocateAndInitPriorityConfirmablePostMessage(kUriEnergyScan));
    CoapResponseContext     context = {aExpectedCode, false};

    VerifyOrQuit(message != nullptr);
    SuccessOrQuit(Tlv::Append<MeshCoP::CommissionerSessionIdTlv>(
        *message, aCommissioner.Get<MeshCoP::Commissioner>().GetSessionId()));
    SuccessOrQuit(MeshCoP::ChannelMaskTlv::AppendTo(*message, aChannelMask));
    SuccessOrQuit(Tlv::Append<MeshCoP::CountTlv>(*message, aCount));
    SuccessOrQuit(Tlv::Append<MeshCoP::PeriodTlv>(*message, aPeriod));
    SuccessOrQuit(Tlv::Append<MeshCoP::ScanDurationTlv>(*message, aScanDuration));
    SuccessOrQuit(agent.SendMessageTo(message.PassOwnership(), aTarget.Get<Mle::Mle>().GetMeshLocalRloc(),
                                      HandleCoapResponse, &context));

    Core::Get().AdvanceTime(kAckWaitTime);
    VerifyOrQuit(context.mReceived);
}

void TestScanServers(void)
{
    Core                 nexus;
    Node                &leader1      = nexus.CreateNode();
    Node                &router1      = nexus.CreateNode();
    Node                &commissioner = nexus.CreateNode();
    Node                &leader2      = nexus.CreateNode();
    PanIdConflictContext conflictCtx;
    EnergyReportContext  energyCtx;

    leader1.SetName("LEADER_1");
    router1.SetName("ROUTER_1");
    commissioner.SetName("COMMISSIONER");
    leader2.SetName("LEADER_2");

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    Log("Form two networks with the same PAN ID on different channels");

    AllowLinkBetween(leader1, router1);
    AllowLinkBetween(leader1, commissioner);
    AllowLinkBetween(router1, leader2);

    {
        MeshCoP::Dataset::Info datasetInfo;

        SuccessOrQuit(datasetInfo.GenerateRandom(leader1.GetInstance()));
        datasetInfo.Set<MeshCoP::Dataset::kPanId>(kPanId);
        datasetInfo.Set<MeshCoP::Dataset::kChannel>(kPrimaryChannel);
        leader1.Get<MeshCoP::ActiveDatasetManager>().SaveLocal(datasetInfo);

        leader1.Get<ThreadNetif>().Up();
        SuccessOrQuit(leader1.Get<Mle::Mle>().Start());
    }

    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader1.Get<Mle::Mle>().IsLeader());

    router1.Join(leader1);
    commissioner.Join(leader1);

    nexus.AdvanceTime(kJoinTime);
    VerifyOrQuit(router1.Get<Mle::Mle>().IsAttached());
    VerifyOrQuit(commissioner.Get<Mle::Mle>().IsAttached());

    for (uint16_t i = 0; (i < 200) && (!router1.Get<Mle::Mle>().IsRouter() || !commissioner.Get<Mle::Mle>().IsRouter());
         i++)
    {
        nexus.AdvanceTime(Time::kOneSecondInMsec);
    }

    VerifyOrQuit(router1.Get<Mle::Mle>().IsRouter());
    VerifyOrQuit(commissioner.Get<Mle::Mle>().IsRouter());

    SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().Start(nullptr, nullptr, nullptr));
    nexus.AdvanceTime(kPetitionTime);
    VerifyOrQuit(commissioner.Get<MeshCoP::Commissioner>().IsActive());

    {
        MeshCoP::Dataset::Info datasetInfo;

        SuccessOrQuit(leader1.Get<MeshCoP::ActiveDatasetManager>().Read(datasetInfo));
        datasetInfo.Set<MeshCoP::Dataset::kChannel>(kSecondaryChannel);

        leader2.Get<MeshCoP::ActiveDatasetManager>().SaveLocal(datasetInfo);
        leader2.Get<ThreadNetif>().Up();
        SuccessOrQuit(leader2.Get<Mle::Mle>().Start());
    }

    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader2.Get<Mle::Mle>().IsLeader());

    // Stop background ChannelMonitor on router1 for deterministic MAC scan overlap timing.
    IgnoreError(router1.Get<Utils::ChannelMonitor>().Stop());

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Case 1: Full 16-channel MGMT_PANID_QUERY starting during EnergyScanServer period gap");

    {
        uint32_t energyMask = (1U << kPrimaryChannel) | (1U << (kPrimaryChannel + 1));

        conflictCtx.Clear();
        energyCtx.Clear();

        // EnergyScanServer scans ch 11 at t=1000..1100 ms, then waits 400 ms (t=1100..1500 ms).
        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendEnergyScanQuery(
            energyMask, /* aCount */ 2, /* aPeriod */ 400, /* aScanDuration */ 100,
            router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandleEnergyReport, &energyCtx));

        // Reject duplicate energy scan query while the first one is active.
        nexus.AdvanceTime(kAckWaitTime);
        SendRawEnergyScanExpectCode(commissioner, router1, energyMask, 1, 200, 32, Coap::kCodeServiceUnavailable);

        // PanIdQueryServer fires at t~1400 ms (inside EnergyScanServer's period gap) and runs a
        // full 16-channel active scan (~4.8 s), forcing EnergyScanServer to retry on kErrorBusy.
        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendPanIdQuery(
            kPanId, kAllChannelsMask, router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandlePanIdConflict, &conflictCtx));

        // At t=1600 ms, EnergyScanServer's second channel timer (t~1500 ms) has fired while active scan holds MAC.
        nexus.AdvanceTime(1200);
        VerifyOrQuit(router1.Get<Mac::Mac>().IsActiveScanInProgress());

        nexus.AdvanceTime(14 * Time::kOneSecondInMsec);

        VerifyOrQuit(conflictCtx.mCount == 1);
        VerifyOrQuit(conflictCtx.mPanId == kPanId);
        VerifyOrQuit(conflictCtx.mChannelMask == ((1U << kPrimaryChannel) | (1U << kSecondaryChannel)));

        VerifyOrQuit(energyCtx.mCount == 1);
        VerifyOrQuit(energyCtx.mChannelMask == energyMask);
        VerifyOrQuit(energyCtx.mEnergyListLength == 4);
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Case 2: MGMT_PANID_QUERY firing while EnergyScanServer holds MAC preserves channel mask");

    {
        uint32_t energyMask = (1U << kPrimaryChannel) | (1U << (kPrimaryChannel + 1)) | (1U << (kPrimaryChannel + 2));

        conflictCtx.Clear();
        energyCtx.Clear();

        // Use scanDuration + period = 500 ms (matching kScanRetryDelay) to also exercise retry jitter.
        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendEnergyScanQuery(
            energyMask, /* aCount */ 2, /* aPeriod */ 100, /* aScanDuration */ 400,
            router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandleEnergyReport, &energyCtx));

        // PanIdQueryServer fires at t~1100 ms while EnergyScanServer holds the MAC (t=1000..1400 ms).
        // Querying only kSecondaryChannel verifies mChannelMask is preserved across retries (if cleared
        // to 0, Mac::ActiveScan would scan all channels and also report kPrimaryChannel).
        nexus.AdvanceTime(100);
        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendPanIdQuery(
            kPanId, 1U << kSecondaryChannel, router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandlePanIdConflict,
            &conflictCtx));

        // At t=1200 ms, PanIdQueryServer's initial timer (t~1100 ms) has fired while energy scan holds MAC.
        nexus.AdvanceTime(1100);
        VerifyOrQuit(router1.Get<Mac::Mac>().IsEnergyScanInProgress());

        nexus.AdvanceTime(14 * Time::kOneSecondInMsec);

        VerifyOrQuit(conflictCtx.mCount == 1);
        VerifyOrQuit(conflictCtx.mPanId == kPanId);
        VerifyOrQuit(conflictCtx.mChannelMask == (1U << kSecondaryChannel));

        VerifyOrQuit(energyCtx.mCount == 1);
        VerifyOrQuit(energyCtx.mChannelMask == energyMask);
        VerifyOrQuit(energyCtx.mEnergyListLength == 6);
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Case 3: Exhausting busy retries stops cleanly so subsequent queries succeed");

    {
        uint32_t energyMask   = 1U << kPrimaryChannel;
        bool     linkScanDone = false;

        conflictCtx.Clear();
        energyCtx.Clear();

        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendPanIdQuery(
            kPanId, 1U << kSecondaryChannel, router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandlePanIdConflict,
            &conflictCtx));
        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendEnergyScanQuery(
            energyMask, /* aCount */ 1, /* aPeriod */ 100, /* aScanDuration */ 32,
            router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandleEnergyReport, &energyCtx));

        // Let router1 receive both TMF requests before starting a 16-second link energy scan
        // that outlasts kScanDelay + kMaxScanRetries * (kScanRetryDelay + kScanRetryJitter) (13 s).
        nexus.AdvanceTime(kAckWaitTime);
        SuccessOrQuit(
            router1.Get<Mac::Mac>().EnergyScan(kAllChannelsMask, 1000, HandleLinkEnergyScanResult, &linkScanDone));

        nexus.AdvanceTime(18 * Time::kOneSecondInMsec);

        VerifyOrQuit(linkScanDone);
        VerifyOrQuit(conflictCtx.mCount == 0);
        VerifyOrQuit(energyCtx.mCount == 0);

        // Both servers must accept fresh queries after exhausting retries.
        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendPanIdQuery(
            kPanId, 1U << kSecondaryChannel, router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandlePanIdConflict,
            &conflictCtx));
        nexus.AdvanceTime(kResponseTime);
        VerifyOrQuit(conflictCtx.mCount == 1);
        VerifyOrQuit(conflictCtx.mChannelMask == (1U << kSecondaryChannel));

        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendEnergyScanQuery(
            energyMask, /* aCount */ 1, /* aPeriod */ 100, /* aScanDuration */ 32,
            router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandleEnergyReport, &energyCtx));
        nexus.AdvanceTime(kResponseTime);
        VerifyOrQuit(energyCtx.mCount == 1);
        VerifyOrQuit(energyCtx.mEnergyListLength == 1);
    }

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    Log("Case 4: Non-busy MAC error (kErrorInvalidState) stops immediately without retrying");

    {
        uint32_t energyMask = 1U << kPrimaryChannel;

        conflictCtx.Clear();
        energyCtx.Clear();

        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendPanIdQuery(
            kPanId, 1U << kSecondaryChannel, router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandlePanIdConflict,
            &conflictCtx));
        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendEnergyScanQuery(
            energyMask, /* aCount */ 1, /* aPeriod */ 100, /* aScanDuration */ 32,
            router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandleEnergyReport, &energyCtx));

        // Wait for router1 to receive both requests, then disable its MAC before kScanDelay (1000 ms) fires.
        nexus.AdvanceTime(kAckWaitTime);
        router1.Get<Mle::Mle>().Stop();
        router1.Get<ThreadNetif>().Down();
        router1.Get<Mac::Mac>().SetEnabled(false);

        // Advance just past kScanDelay (1000 ms) so both timers fire while MAC is disabled,
        // then re-enable immediately so any erroneous retry would have succeeded.
        nexus.AdvanceTime(1000);
        router1.Get<ThreadNetif>().Up();
        SuccessOrQuit(router1.Get<Mle::Mle>().Start());
        IgnoreError(router1.Get<Utils::ChannelMonitor>().Stop());

        nexus.AdvanceTime(kJoinTime);
        VerifyOrQuit(router1.Get<Mle::Mle>().IsAttached());
        VerifyOrQuit(conflictCtx.mCount == 0);
        VerifyOrQuit(energyCtx.mCount == 0);

        // Fresh queries must succeed cleanly after the kErrorInvalidState stop.
        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendPanIdQuery(
            kPanId, 1U << kSecondaryChannel, router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandlePanIdConflict,
            &conflictCtx));
        nexus.AdvanceTime(kResponseTime);
        VerifyOrQuit(conflictCtx.mCount == 1);
        VerifyOrQuit(conflictCtx.mChannelMask == (1U << kSecondaryChannel));

        SuccessOrQuit(commissioner.Get<MeshCoP::Commissioner>().SendEnergyScanQuery(
            energyMask, /* aCount */ 1, /* aPeriod */ 100, /* aScanDuration */ 32,
            router1.Get<Mle::Mle>().GetMeshLocalRloc(), HandleEnergyReport, &energyCtx));
        nexus.AdvanceTime(kResponseTime);
        VerifyOrQuit(energyCtx.mCount == 1);
        VerifyOrQuit(energyCtx.mEnergyListLength == 1);
    }
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestScanServers();
    printf("All tests passed\n");
    return 0;
}
