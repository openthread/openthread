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

static constexpr uint32_t kFormNetworkTime  = 13 * 1000;
static constexpr uint32_t kAttachAsSsedTime = 20 * 1000;
static constexpr uint32_t kCslSyncTime      = 5 * 1000;
static constexpr uint32_t kCslPeriodMs      = 500;
static constexpr uint16_t kCslPeriod        = kCslPeriodMs * 1000 / OT_US_PER_TEN_SYMBOLS;
static constexpr uint16_t kEchoPayloadSize  = 10;
static constexpr uint16_t kEchoIdentifier   = 0x5829;
static constexpr uint16_t kScanDuration     = 100;
static constexpr uint32_t kScanStartBeforeW = 50; // Start the scan 50 ms before the CSL window `W`.

static uint64_t DetermineNextCslWindow(const Child &aChild, uint64_t aNow)
{
    // Same computation as `CslTxScheduler::NeighborInfo::DetermineNextCslWindow()` with a zero lead time.

    uint32_t period      = Mac::CslPeriodToUsec(aChild.GetCslPeriod());
    uint64_t firstWindow = aChild.GetLastRxTimestamp() + aChild.GetCslPhase() * ot::Radio::kTenSymbolsDuration;
    uint64_t window      = aNow - (aNow % period) + (firstWindow % period);

    while (window < aNow)
    {
        window += period;
    }

    return window;
}

void TestCslTxWindowReschedule(void)
{
    /**
     * Checks that a CSL transmission which is pending in `Mac` while its target CSL window is moved to a later
     * CSL period does not keep `Mac` (and the radio) busy until that later window.
     *
     * - The CSL timer of the Leader fires for window `W` while `Mac` is busy (energy scan), so the CSL TX operation
     *   stays pending in `Mac`.
     * - After `W`, `CslTxScheduler::Update()` reschedules the CSL TX to the next window `W + period` (as done when
     *   a CSL IE is received from the SSED, e.g. in an Enh-ACK).
     * - When the scan ends, the pending CSL TX operation starts. It must be aborted and rescheduled, not handed to
     *   the radio with a target time one CSL period ahead.
     */

    Core     nexus;
    Node    &leader = nexus.CreateNode();
    Node    &ssed   = nexus.CreateNode();
    Child   *child;
    uint64_t window;
    uint32_t rxSuccessBefore;

    leader.SetName("LEADER");
    ssed.SetName("SSED");

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: Form network, attach SSED and enable CSL (period %lu ms)", ToUlong(kCslPeriodMs));

    AllowLinkBetween(leader, ssed);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    ssed.Join(leader, Node::kAsSed);
    nexus.AdvanceTime(kAttachAsSsedTime);
    VerifyOrQuit(ssed.Get<Mle::Mle>().IsChild());

    ssed.Get<Mle::Mle>().SetCslPeriod(kCslPeriod);
    nexus.AdvanceTime(kCslSyncTime);
    VerifyOrQuit(ssed.Get<Mac::Mac>().IsCslEnabled());

    child = leader.Get<ChildTable>().FindChild(ssed.Get<Mac::Mac>().GetExtAddress(), Child::kInStateValid);
    VerifyOrQuit(child != nullptr);
    VerifyOrQuit(child->IsCslSynchronized());

    nexus.SendAndVerifyEchoRequest(leader, ssed.Get<Mle::Mle>().GetMeshLocalEid(), kEchoPayloadSize, 64,
                                   2 * kCslPeriodMs);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Queue a frame for the SSED while the Leader MAC is busy");

    window = DetermineNextCslWindow(*child, nexus.GetNowMicro64() + Time::MsecToUsec(kScanStartBeforeW + 10));
    nexus.AdvanceTime(static_cast<uint32_t>((window - nexus.GetNowMicro64()) / 1000) - kScanStartBeforeW);

    SuccessOrQuit(leader.Get<Mac::Mac>().EnergyScan(1UL << leader.Get<Mac::Mac>().GetPanChannel(), kScanDuration,
                                                    nullptr, nullptr));
    nexus.AdvanceTime(1);

    rxSuccessBefore = ssed.Get<MeshForwarder>().GetCounters().mRxSuccess;
    leader.SendEchoRequest(ssed.Get<Mle::Mle>().GetMeshLocalEid(), kEchoIdentifier, kEchoPayloadSize);

    // Advance past `W`: the CSL timer fired before `W`, the CSL TX operation is pending in `Mac`.
    nexus.AdvanceTime(kScanStartBeforeW + 10);
    VerifyOrQuit(nexus.GetNowMicro64() > window);
    VerifyOrQuit(leader.Get<Mac::Mac>().IsEnergyScanInProgress());

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: Move the CSL window to the next period while the CSL TX is pending");

    leader.Get<CslTxScheduler>().Update();

    Log("---------------------------------------------------------------------------------------");
    Log("Step 4: Verify the Leader MAC is not blocked until the next CSL window");

    // The scan ends at `W + 50 ms`. The next CSL window is at `W + 500 ms`.
    nexus.AdvanceTime(kScanDuration);
    VerifyOrQuit(!leader.Get<Mac::Mac>().IsEnergyScanInProgress());
    VerifyOrQuit(!leader.Get<Mac::Mac>().IsInTransmitState());

    Log("---------------------------------------------------------------------------------------");
    Log("Step 5: Verify the frame is delivered in the next CSL window");

    nexus.AdvanceTime(kCslPeriodMs);
    VerifyOrQuit(ssed.Get<MeshForwarder>().GetCounters().mRxSuccess > rxSuccessBefore);
    VerifyOrQuit(child->GetIndirectMessageCount() == 0);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestCslTxWindowReschedule();
    printf("All tests passed\n");
    return 0;
}
