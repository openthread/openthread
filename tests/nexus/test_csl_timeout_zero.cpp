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
static constexpr uint32_t kAttachAsSsedTime  = 20 * 1000;
static constexpr uint32_t kIdleCheckWindow   = 10 * 1000;
static constexpr uint16_t kCslPeriod         = 3125; // 500 ms in units of 160 us.
static constexpr uint32_t kMaxPollsPerWindow = 1;

static uint32_t GetTxDataPollCount(Node &aNode) { return aNode.Get<Mac::Mac>().GetCounters().mTxDataPoll; }

void TestCslTimeoutZero(void)
{
    // A CSL timeout of zero is not valid. `Mle::SetCslTimeout()` must reject it and
    // keep the current value, so the keep-alive data poll period of an SSED does not
    // collapse to the minimum poll period.

    Core     nexus;
    Node    &leader = nexus.CreateNode();
    Node    &ssed   = nexus.CreateNode();
    uint32_t cslTimeout;
    uint32_t pollsBefore;
    uint32_t polls;

    leader.SetName("LEADER");
    ssed.SetName("SSED");

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    AllowLinkBetween(leader, ssed);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    ssed.Join(leader, Node::kAsSed);
    ssed.Get<Mle::Mle>().SetCslPeriod(kCslPeriod);
    nexus.AdvanceTime(kAttachAsSsedTime);
    VerifyOrQuit(ssed.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(ssed.Get<Mle::Mle>().IsCslEnabled());

    cslTimeout = ssed.Get<Mle::Mle>().GetCslTimeout();
    VerifyOrQuit(cslTimeout > 0);
    Log("Child timeout %lu s, CSL timeout %lu s", ToUlong(ssed.Get<Mle::Mle>().GetTimeout()), ToUlong(cslTimeout));

    pollsBefore = GetTxDataPollCount(ssed);
    nexus.AdvanceTime(kIdleCheckWindow);
    polls = GetTxDataPollCount(ssed) - pollsBefore;
    Log("Default CSL timeout: %lu data polls in %lu ms, poll period %lu ms", ToUlong(polls), ToUlong(kIdleCheckWindow),
        ToUlong(ssed.Get<DataPollSender>().GetKeepAlivePollPeriod()));
    VerifyOrQuit(polls <= kMaxPollsPerWindow);

    VerifyOrQuit(ssed.Get<Mle::Mle>().SetCslTimeout(0) == kErrorInvalidArgs);
    VerifyOrQuit(ssed.Get<Mle::Mle>().GetCslTimeout() == cslTimeout);
    nexus.AdvanceTime(kIdleCheckWindow);

    pollsBefore = GetTxDataPollCount(ssed);
    nexus.AdvanceTime(kIdleCheckWindow);
    polls = GetTxDataPollCount(ssed) - pollsBefore;
    Log("After rejected CSL timeout 0: %lu data polls in %lu ms, poll period %lu ms", ToUlong(polls),
        ToUlong(kIdleCheckWindow), ToUlong(ssed.Get<DataPollSender>().GetKeepAlivePollPeriod()));
    VerifyOrQuit(ssed.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(polls <= kMaxPollsPerWindow);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestCslTimeoutZero();

    printf("All tests passed\n");
    return 0;
}
