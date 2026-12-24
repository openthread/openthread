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

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormNetworkTime   = 13 * 1000;
static constexpr uint32_t kAttachAsChildTime = 10 * 1000;
static constexpr uint32_t kSettleTime        = 5 * 1000;
static constexpr uint32_t kIdleCheckWindow   = 3 * 1000;
static constexpr uint32_t kFastPollPeriod    = 188;

// Default threshold is 100 ms.
// A 100 ms CSL period guarantees a CSL sample is always within <= 100 ms.
static constexpr uint32_t kShortCslPeriodMs = 100;
static constexpr uint16_t kShortCslPeriod   = kShortCslPeriodMs * 1000 / OT_US_PER_TEN_SYMBOLS;

static constexpr uint32_t kLongCslPeriodMs = 5000;
static constexpr uint16_t kLongCslPeriod   = kLongCslPeriodMs * 1000 / OT_US_PER_TEN_SYMBOLS;

static constexpr uint32_t kCslTimeoutSec = 10;

static uint32_t GetTxDataPollCount(Node &aNode) { return aNode.Get<Mac::Mac>().GetCounters().mTxDataPoll; }

void TestDataPollCslCoordination(void)
{
    Core            nexus;
    Node           &leader = nexus.CreateNode();
    Node           &ssed   = nexus.CreateNode();
    DataPollSender &sender = ssed.Get<DataPollSender>();
    Child          *child;
    uint32_t        pollsBefore;

    leader.SetName("LEADER");
    ssed.SetName("SSED");

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelInfo));

    AllowLinkBetween(leader, ssed);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    ssed.Join(leader, Node::kAsSed);
    nexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(ssed.Get<Mle::Mle>().IsChild());

    child = leader.Get<ChildTable>().FindChild(ssed.Get<Mac::Mac>().GetExtAddress(), Child::kInStateValid);
    VerifyOrQuit(child != nullptr);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 1: Speculative fast polls sent normally when CSL is disabled");

    nexus.AdvanceTime(kSettleTime);
    pollsBefore = GetTxDataPollCount(ssed);

    sender.RequestFastPolls(DataPollSender::kRequesterUser, 3);
    nexus.AdvanceTime(kIdleCheckWindow);
    VerifyOrQuit(GetTxDataPollCount(ssed) == pollsBefore + 3);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 2: Speculative fast polls skipped when CSL sample is within threshold");

    ssed.Get<Mle::Mle>().SetCslPeriod(kShortCslPeriod);
    SuccessOrQuit(ssed.Get<Mle::Mle>().SetCslTimeout(kCslTimeoutSec));
    nexus.AdvanceTime(kSettleTime);
    VerifyOrQuit(child->IsCslSynchronized());

    pollsBefore = GetTxDataPollCount(ssed);
    sender.RequestFastPolls(DataPollSender::kRequesterSrpClient, 4);
    nexus.AdvanceTime(4 * kFastPollPeriod + 100);

    VerifyOrQuit(GetTxDataPollCount(ssed) == pollsBefore);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 3: Explicit SendDataPoll() is never skipped even when CSL sample is imminent");

    pollsBefore = GetTxDataPollCount(ssed);
    SuccessOrQuit(sender.SendDataPoll());
    nexus.AdvanceTime(100);
    VerifyOrQuit(GetTxDataPollCount(ssed) == pollsBefore + 1);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 4: Mandatory keep-alive / CSL auto-sync poll transmitted before max poll period elapses");

    pollsBefore = GetTxDataPollCount(ssed);

    for (uint8_t i = 0; i < 6; i++)
    {
        sender.RequestFastPolls(DataPollSender::kRequesterMle, 10);
        nexus.AdvanceTime(2000);
    }

    VerifyOrQuit(GetTxDataPollCount(ssed) > pollsBefore);
    VerifyOrQuit(child->IsCslSynchronized());

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 5: Mandatory Frame Pending follow-up poll transmitted even when CSL sample is imminent");

    pollsBefore = GetTxDataPollCount(ssed);
    nexus.SendAndVerifyEchoRequest(leader, ssed.Get<Mle::Mle>().GetMeshLocalEid(), /* aPayloadSize */ 200);
    VerifyOrQuit(GetTxDataPollCount(ssed) > pollsBefore);
    VerifyOrQuit(child->GetIndirectMessageCount() == 0);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 6: Speculative fast polls sent normally when next CSL sample is beyond threshold");

    ssed.Get<Mle::Mle>().SetCslPeriod(kLongCslPeriod);
    nexus.AdvanceTime(kSettleTime);
    VerifyOrQuit(!ssed.Get<Mac::Mac>().IsCslSampleSoon(OPENTHREAD_CONFIG_MAC_DATA_POLL_SKIP_CSL_THRESHOLD));

    pollsBefore = GetTxDataPollCount(ssed);
    sender.RequestFastPolls(DataPollSender::kRequesterUser, 3);
    nexus.AdvanceTime(3 * kFastPollPeriod + 100);
    VerifyOrQuit(GetTxDataPollCount(ssed) == pollsBefore + 3);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 7: Mandatory attach mode polls transmitted even when CSL sample is imminent");

    ssed.Get<Mle::Mle>().SetCslPeriod(kShortCslPeriod);
    nexus.AdvanceTime(kSettleTime);
    VerifyOrQuit(child->IsCslSynchronized());

    pollsBefore = GetTxDataPollCount(ssed);
    sender.SetAttachMode(true);
    nexus.AdvanceTime(kIdleCheckWindow);
    sender.SetAttachMode(false);
    VerifyOrQuit(GetTxDataPollCount(ssed) > pollsBefore);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 8: Fast-poll expiry or cancellation near max poll period preserves keep-alive deadline");

    // Synchronize the keep-alive timer with an explicit poll, then advance ~8 s (near DetermineMaxPollPeriod() ~9 s).
    SuccessOrQuit(sender.SendDataPoll());
    nexus.AdvanceTime(8000);
    VerifyOrQuit(child->IsCslSynchronized());

    // Request 2 fast polls (skipped within 100 ms CSL period) and let them expire naturally.
    // The keep-alive poll must still fire before kCslTimeoutSec (10 s) elapses.
    pollsBefore = GetTxDataPollCount(ssed);
    sender.RequestFastPolls(DataPollSender::kRequesterUser, 2);
    nexus.AdvanceTime(2000);
    VerifyOrQuit(GetTxDataPollCount(ssed) == pollsBefore + 1);
    VerifyOrQuit(child->IsCslSynchronized());

    // Repeat with CancelFastPolls() after the first fast poll is skipped.
    SuccessOrQuit(sender.SendDataPoll());
    nexus.AdvanceTime(8000);
    pollsBefore = GetTxDataPollCount(ssed);
    sender.RequestFastPolls(DataPollSender::kRequesterUser, 5);
    nexus.AdvanceTime(50);
    sender.CancelFastPolls(DataPollSender::kRequesterUser);
    nexus.AdvanceTime(2000);
    VerifyOrQuit(GetTxDataPollCount(ssed) == pollsBefore + 1);
    VerifyOrQuit(child->IsCslSynchronized());
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestDataPollCslCoordination();

    printf("All tests passed\n");
    return 0;
}
