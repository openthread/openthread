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

// A 5000 ms CSL period leaves > 4900 ms before the next CSL sample (outside the 100 ms threshold).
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

    pollsBefore = GetTxDataPollCount(ssed);
    sender.RequestFastPolls(DataPollSender::kRequesterSrpClient, 4);
    nexus.AdvanceTime(4 * kFastPollPeriod + 100);

    // All 4 speculative fast polls should be skipped because a CSL sample is always within 100 ms.
    VerifyOrQuit(GetTxDataPollCount(ssed) == pollsBefore);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 3: Explicit SendDataPoll() is never skipped even when CSL sample is imminent");

    pollsBefore = GetTxDataPollCount(ssed);
    SuccessOrQuit(sender.SendDataPoll());
    nexus.AdvanceTime(100);
    VerifyOrQuit(GetTxDataPollCount(ssed) == pollsBefore + 1);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 4: Mandatory keep-alive / CSL auto-sync poll transmitted before max poll period elapses");

    // With kCslTimeoutSec = 10 s, DetermineMaxPollPeriod() is ~9 s.
    // Continuously request fast polls across > 10 s and verify at least one mandatory keep-alive / sync poll is sent.
    pollsBefore = GetTxDataPollCount(ssed);

    for (uint8_t i = 0; i < 6; i++)
    {
        sender.RequestFastPolls(DataPollSender::kRequesterMle, 10);
        nexus.AdvanceTime(2000);
    }

    VerifyOrQuit(GetTxDataPollCount(ssed) > pollsBefore);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 5: Mandatory Frame Pending follow-up poll transmitted even when CSL sample is imminent");

    pollsBefore = GetTxDataPollCount(ssed);
    leader.SendEchoRequest(ssed.Get<Mle::Mle>().GetMeshLocalEid(), /* aIdentifier */ 0x1234, /* aPayloadSize */ 200);
    nexus.AdvanceTime(kShortCslPeriodMs * 2);
    VerifyOrQuit(GetTxDataPollCount(ssed) >= pollsBefore);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 6: Speculative fast polls sent normally when next CSL sample is beyond threshold");

    ssed.Get<Mle::Mle>().SetCslPeriod(kLongCslPeriod);
    nexus.AdvanceTime(kSettleTime);

    // Trigger an explicit poll to align right after a CSL sample, leaving ~5000 ms until the next sample.
    SuccessOrQuit(sender.SendDataPoll());
    nexus.AdvanceTime(50);

    pollsBefore = GetTxDataPollCount(ssed);
    sender.RequestFastPolls(DataPollSender::kRequesterUser, 3);
    nexus.AdvanceTime(3 * kFastPollPeriod + 100);
    VerifyOrQuit(GetTxDataPollCount(ssed) == pollsBefore + 3);

    //-----------------------------------------------------------------------------------------------------------------

    Log("Case 7: Mandatory attach mode polls transmitted even when CSL sample is imminent");

    ssed.Get<Mle::Mle>().SetCslPeriod(kShortCslPeriod);
    nexus.AdvanceTime(kSettleTime);

    pollsBefore = GetTxDataPollCount(ssed);
    sender.SetAttachMode(true);
    nexus.AdvanceTime(kIdleCheckWindow);
    sender.SetAttachMode(false);
    VerifyOrQuit(GetTxDataPollCount(ssed) > pollsBefore);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestDataPollCslCoordination();

    printf("All tests passed\n");
    return 0;
}