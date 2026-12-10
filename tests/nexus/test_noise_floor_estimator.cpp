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

static constexpr int8_t kSensitivity = Radio::kRadioSensitivity;

static int8_t NoiseFloorOf(Node &aNode) { return aNode.Get<Mac::Mac>().GetNoiseFloor(); }

void TestNoiseFloorEstimator(void)
{
    Core nexus;

    Node &leader = nexus.CreateNode();
    Node &router = nexus.CreateNode();
    Node &sed    = nexus.CreateNode();

    leader.SetName("Leader");
    router.SetName("Router");
    sed.SetName("SED");

    AllowLinkBetween(leader, router);
    AllowLinkBetween(leader, sed);

    // Each node sees a different, steady channel noise level.
    leader.mRadio.SetNoiseRssi(-80);
    router.mRadio.SetNoiseRssi(-90);
    sed.mRadio.SetNoiseRssi(-70);

    nexus.AdvanceTime(0);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: Before Thread starts, the noise floor is the receive sensitivity");

    VerifyOrQuit(leader.Get<Mac::NoiseFloorEstimator>().IsEnabled());
    VerifyOrQuit(NoiseFloorOf(leader) == kSensitivity);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Form network");

    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(200 * 1000);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    sed.Join(leader, Node::kAsSed);
    nexus.AdvanceTime(200 * 1000);
    VerifyOrQuit(sed.Get<Mle::Mle>().IsChild());

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: Rx-on-when-idle devices use their measured noise floor; the SED keeps the sensitivity");

    VerifyOrQuit(NoiseFloorOf(leader) == -80);
    VerifyOrQuit(NoiseFloorOf(router) == -90);
    VerifyOrQuit(NoiseFloorOf(sed) == kSensitivity);

    {
        uint8_t deviation;

        // Steady noise has no spread; a sleepy device has no estimate, so no deviation either.
        SuccessOrQuit(leader.Get<Mac::NoiseFloorEstimator>().GetDeviation(deviation));
        VerifyOrQuit(deviation == 0);
        VerifyOrQuit(sed.Get<Mac::NoiseFloorEstimator>().GetDeviation(deviation) == kErrorInvalidState);
    }

    // The bare `noisefloor` command reports both values, and leaves out the deviation when there is no estimate.
    leader.InputCli("noisefloor");
    VerifyOrQuit(leader.IsCliOutputSuccess());
    VerifyOrQuit(leader.GetCliOutputLines().GetLength() == 3);
    VerifyOrQuit(leader.GetCliOutputLines()[0].Matches("Noise Floor: -80 dBm"));
    VerifyOrQuit(leader.GetCliOutputLines()[1].Matches("Deviation: 0 dB"));

    sed.InputCli("noisefloor");
    VerifyOrQuit(sed.IsCliOutputSuccess());
    VerifyOrQuit(sed.GetCliOutputLines().GetLength() == 2);
    VerifyOrQuit(sed.GetCliOutputLines()[0].Matches("Noise Floor: -100 dBm"));

    Log("---------------------------------------------------------------------------------------");
    Log("Step 4: Link margin to a neighbor is measured from the noise floor estimate");

    {
        Router *routerEntry = leader.Get<RouterTable>().FindRouterByRloc16(router.Get<Mle::Mle>().GetRloc16());
        int8_t  rss;

        VerifyOrQuit(routerEntry != nullptr);
        rss = routerEntry->GetLinkInfo().GetAverageRss();
        VerifyOrQuit(rss != ot::Radio::kInvalidRssi);

        VerifyOrQuit(routerEntry->GetLinkInfo().GetLinkMargin() == ComputeLinkMargin(-80, rss));

        // Disabling the estimator restores the receive sensitivity as the basis.
        leader.Get<Mac::NoiseFloorEstimator>().SetEnabled(false);
        VerifyOrQuit(NoiseFloorOf(leader) == kSensitivity);

        {
            uint8_t deviation;

            VerifyOrQuit(leader.Get<Mac::NoiseFloorEstimator>().GetDeviation(deviation) == kErrorInvalidState);
        }
        VerifyOrQuit(routerEntry->GetLinkInfo().GetLinkMargin() == ComputeLinkMargin(kSensitivity, rss));

        // Re-enabling adopts the first new sample outright.
        leader.Get<Mac::NoiseFloorEstimator>().SetEnabled(true);
        nexus.AdvanceTime(1000);
        VerifyOrQuit(NoiseFloorOf(leader) == -80);
    }

    Log("---------------------------------------------------------------------------------------");
    Log("Step 5: The estimate tracks a change in the channel noise");

    leader.mRadio.SetNoiseRssi(-70);
    nexus.AdvanceTime(1000);
    VerifyOrQuit(NoiseFloorOf(leader) < -75); // Slow to react to a short change.

    nexus.AdvanceTime(60 * 1000);
    VerifyOrQuit(NoiseFloorOf(leader) >= -71);
    VerifyOrQuit(NoiseFloorOf(leader) <= -70);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 6: A child that changes to rx-on-when-idle starts using its measured noise floor");

    SuccessOrQuit(sed.Get<Mle::Mle>().SetDeviceMode(
        Mle::DeviceMode(Mle::DeviceMode::kModeRxOnWhenIdle | Mle::DeviceMode::kModeFullNetworkData)));
    nexus.AdvanceTime(10 * 1000);
    VerifyOrQuit(sed.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(NoiseFloorOf(sed) == -70);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 7: Changing back to sleepy restores the receive sensitivity");

    SuccessOrQuit(sed.Get<Mle::Mle>().SetDeviceMode(Mle::DeviceMode(Mle::DeviceMode::kModeFullNetworkData)));
    nexus.AdvanceTime(10 * 1000);
    VerifyOrQuit(sed.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(NoiseFloorOf(sed) == kSensitivity);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 8: Stopping Thread discards the estimate");

    router.Get<Mle::Mle>().Stop();
    nexus.AdvanceTime(1000);
    VerifyOrQuit(NoiseFloorOf(router) == kSensitivity);
}

static void HandleEnergyScanResult(otEnergyScanResult *aResult, void *aContext)
{
    if (aResult == nullptr)
    {
        (*static_cast<uint16_t *>(aContext))++;
    }
}

static void HandleActiveScanResult(otActiveScanResult *aResult, void *aContext)
{
    if (aResult == nullptr)
    {
        (*static_cast<uint16_t *>(aContext))++;
    }
}

void TestNoiseFloorWithChannelScans(void)
{
    // Scans move the radio to other channels. Readings taken there must never reach the estimate of the operating
    // channel. Every other channel is made 40 dB noisier than the operating channel, so a single stray sample would
    // raise the estimate by about 1 dB.

    static constexpr int8_t   kPanChannelNoise   = -80;
    static constexpr int8_t   kOtherChannelNoise = -40;
    static constexpr uint32_t kAllChannels       = ot::Radio::kSupportedChannels;

    Core     nexus;
    uint16_t energyScansDone = 0;
    uint16_t activeScansDone = 0;
    uint8_t  panChannel;

    Node &leader = nexus.CreateNode();
    Node &router = nexus.CreateNode();

    leader.SetName("Leader");
    router.SetName("Router");

    AllowLinkBetween(leader, router);

    nexus.AdvanceTime(0);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: Form network; the operating channel is quiet, every other channel is noisy");

    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(200 * 1000);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    panChannel = leader.Get<Mac::Mac>().GetPanChannel();

    Node *nodes[] = {&leader, &router};

    for (Node *node : nodes)
    {
        node->mRadio.SetNoiseRssi(kOtherChannelNoise);
        node->mRadio.SetNoiseRssi(panChannel, kPanChannelNoise);

        // Restart the estimate under the new noise levels.
        node->Get<Mac::NoiseFloorEstimator>().SetEnabled(false);
        node->Get<Mac::NoiseFloorEstimator>().SetEnabled(true);
    }

    nexus.AdvanceTime(1000);
    VerifyOrQuit(NoiseFloorOf(leader) == kPanChannelNoise);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Run energy scans (zero and non-zero duration) and active scans across all channels");

    for (uint16_t i = 0; i < 10; i++)
    {
        SuccessOrQuit(leader.Get<Mac::Mac>().EnergyScan(kAllChannels, 0, HandleEnergyScanResult, &energyScansDone));
        nexus.AdvanceTime(1000);
        SuccessOrQuit(leader.Get<Mac::Mac>().EnergyScan(kAllChannels, 300, HandleEnergyScanResult, &energyScansDone));
        nexus.AdvanceTime(10 * 1000);
        SuccessOrQuit(leader.Get<Mac::Mac>().ActiveScan(kAllChannels, 300, HandleActiveScanResult, &activeScansDone));
        nexus.AdvanceTime(10 * 1000);
    }

    VerifyOrQuit(energyScansDone == 20);
    VerifyOrQuit(activeScansDone == 10);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: Channel Monitor saw the noisy channels, and the estimate kept only the operating channel");

    VerifyOrQuit(leader.Get<Utils::ChannelMonitor>().GetSampleCount() > 0);
    VerifyOrQuit(leader.Get<Utils::ChannelMonitor>().GetChannelOccupancy(panChannel) == 0);
    VerifyOrQuit(leader.Get<Utils::ChannelMonitor>().GetChannelOccupancy(
                     panChannel == ot::Radio::kChannelMin ? panChannel + 1 : panChannel - 1) > 0);

    VerifyOrQuit(NoiseFloorOf(leader) == kPanChannelNoise);
    VerifyOrQuit(NoiseFloorOf(router) == kPanChannelNoise);
}

void TestNoiseFloorWithChannelChange(void)
{
    // A channel change restarts the estimate from the new channel instead of carrying the old channel's average.

    static constexpr int8_t kOldChannelNoise = -80;
    static constexpr int8_t kNewChannelNoise = -95;

    Core    nexus;
    uint8_t oldChannel;
    uint8_t newChannel;

    Node &leader = nexus.CreateNode();
    Node &router = nexus.CreateNode();

    leader.SetName("Leader");
    router.SetName("Router");

    AllowLinkBetween(leader, router);

    nexus.AdvanceTime(0);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: Form network");

    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(200 * 1000);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    oldChannel = leader.Get<Mac::Mac>().GetPanChannel();
    newChannel = (oldChannel == ot::Radio::kChannelMin) ? oldChannel + 1 : oldChannel - 1;

    Node *nodes[] = {&leader, &router};

    for (Node *node : nodes)
    {
        node->mRadio.SetNoiseRssi(kOldChannelNoise);
        node->mRadio.SetNoiseRssi(newChannel, kNewChannelNoise);
        node->Get<Mac::NoiseFloorEstimator>().SetEnabled(false);
        node->Get<Mac::NoiseFloorEstimator>().SetEnabled(true);
    }

    nexus.AdvanceTime(60 * 1000);
    VerifyOrQuit(NoiseFloorOf(leader) == kOldChannelNoise);
    VerifyOrQuit(NoiseFloorOf(router) == kOldChannelNoise);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Change the network channel");

    {
        MeshCoP::Dataset::Info datasetInfo;

        datasetInfo.Clear();
        datasetInfo.Set<MeshCoP::Dataset::kChannel>(newChannel);
        SuccessOrQuit(leader.Get<MeshCoP::DatasetUpdater>().RequestUpdate(datasetInfo, nullptr, nullptr));
    }

    for (uint32_t i = 0; i < 4000; i++)
    {
        if (leader.Get<Mac::Mac>().GetPanChannel() == newChannel &&
            router.Get<Mac::Mac>().GetPanChannel() == newChannel)
        {
            break;
        }

        nexus.AdvanceTime(100);
    }

    VerifyOrQuit(leader.Get<Mac::Mac>().GetPanChannel() == newChannel);
    VerifyOrQuit(router.Get<Mac::Mac>().GetPanChannel() == newChannel);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: Within a second, the estimate is the new channel's noise, not a blend with the old channel");

    // A blend from -80 dBm would still read about -81 dBm after one second.
    nexus.AdvanceTime(1000);
    VerifyOrQuit(NoiseFloorOf(leader) == kNewChannelNoise);
    VerifyOrQuit(NoiseFloorOf(router) == kNewChannelNoise);
}

void TestNoiseFloorAfterStall(void)
{
    // If the main loop stalls, the sampling ticks missed during the stall must not all fire back to back when it
    // resumes: they would read the same moment and give it several samples' weight. Sampling resumes with one
    // sample and then continues every 250 ms from that point.

    Core  nexus;
    Node &leader = nexus.CreateNode();

    leader.SetName("Leader");
    nexus.AdvanceTime(0);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: Form network with a steady -80 dBm channel");

    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    leader.mRadio.SetNoiseRssi(-80);
    leader.Get<Mac::NoiseFloorEstimator>().SetEnabled(false);
    leader.Get<Mac::NoiseFloorEstimator>().SetEnabled(true);
    nexus.AdvanceTime(5 * 1000);
    VerifyOrQuit(NoiseFloorOf(leader) == -80);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Stall the leader's timers for 2 seconds while the channel gets 40 dB noisier");

    leader.mRadio.SetNoiseRssi(-40);
    leader.mAlarmMilli.mScheduled = false;
    nexus.ScheduleAlarmMilli(leader); // Cancels the pending alarm event, keeping the alarm time.
    nexus.AdvanceTime(2 * 1000);
    VerifyOrQuit(NoiseFloorOf(leader) == -80);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: On resume, one sample is taken, not the eight missed ones");

    leader.mAlarmMilli.mScheduled = true;
    nexus.ScheduleAlarmMilli(leader); // The alarm time has passed, so it fires right away.
    nexus.AdvanceTime(1);

    // One -40 dBm sample moves the estimate from -80 to -79 dBm; eight back to back would give -73 dBm.
    VerifyOrQuit(NoiseFloorOf(leader) == -79);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 4: The next sample comes a full interval after the resume");

    nexus.AdvanceTime(200);
    VerifyOrQuit(NoiseFloorOf(leader) == -79);

    nexus.AdvanceTime(100);
    VerifyOrQuit(NoiseFloorOf(leader) == -78);
}

void TestNoiseFloorWithoutIdleRssiCapability(void)
{
    // A radio that does not report `OT_RADIO_CAPS_IDLE_RSSI` must not be sampled. The Nexus radio still returns a
    // valid idle RSSI here, so any sampling would move the noise floor away from the receive sensitivity.

    Core nexus;

    Node &leader = nexus.CreateNode();
    Node &router = nexus.CreateNode();

    router.mRadio.mCaps &= ~static_cast<otRadioCaps>(OT_RADIO_CAPS_IDLE_RSSI);
    router.Reset();

    leader.SetName("Leader");
    router.SetName("Router");

    AllowLinkBetween(leader, router);

    leader.mRadio.SetNoiseRssi(-80);
    router.mRadio.SetNoiseRssi(-80);

    nexus.AdvanceTime(0);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: Form network");

    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(200 * 1000);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Only the radio with the capability has an estimate");

    VerifyOrQuit(NoiseFloorOf(leader) == -80);

    VerifyOrQuit(router.Get<Mac::NoiseFloorEstimator>().IsEnabled());
    VerifyOrQuit(NoiseFloorOf(router) == kSensitivity);

    {
        uint8_t deviation;

        VerifyOrQuit(router.Get<Mac::NoiseFloorEstimator>().GetDeviation(deviation) == kErrorInvalidState);
    }
}

#if OPENTHREAD_CONFIG_MAC_FILTER_ENABLE
void TestNoiseFloorWithRadioFilter(void)
{
    // The radio filter keeps the radio asleep, so no idle RSSI can be read. The estimate must hold its last value while
    // the channel noise changes, and track the channel again once the filter is disabled.

    Core nexus;

    Node &leader = nexus.CreateNode();
    Node &router = nexus.CreateNode();

    leader.SetName("Leader");
    router.SetName("Router");

    AllowLinkBetween(leader, router);

    leader.mRadio.SetNoiseRssi(-80);
    router.mRadio.SetNoiseRssi(-80);

    nexus.AdvanceTime(0);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: Form network");

    leader.Form();
    nexus.AdvanceTime(13 * 1000);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(200 * 1000);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());
    VerifyOrQuit(NoiseFloorOf(router) == -80);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: With the radio filter enabled, a change in the channel noise does not reach the estimate");

    router.Get<Mac::Mac>().SetRadioFilterEnabled(true);
    router.mRadio.SetNoiseRssi(-60);
    nexus.AdvanceTime(60 * 1000);
    VerifyOrQuit(NoiseFloorOf(router) == -80);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: With the radio filter disabled, the estimate tracks the channel noise again");

    router.Get<Mac::Mac>().SetRadioFilterEnabled(false);
    nexus.AdvanceTime(60 * 1000);

    // After a rise the estimate settles just below the input and is rounded down.
    VerifyOrQuit(NoiseFloorOf(router) >= -61);
    VerifyOrQuit(NoiseFloorOf(router) <= -60);
}
#endif

void TestIdleRssiInTimedMode(void)
{
    // In timed mode a frame takes air time. While a frame the node could receive is on the air, the idle RSSI must
    // report no reading, since it would include the frame. `otPlatRadioGetRssi()` has no such limit. Noise set on
    // the node's radio adds to the radio model's ambient noise floor.

    static constexpr uint8_t kChannel = 11;

    Core               nexus;
    RadioModel::Params params = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);

    params.mShadowFadingSigmaDb  = 0.0; // No fading, so readings are exact.
    params.mTimeFadingSigmaMaxDb = 0.0;
    nexus.GetRadioModel().SetParams(params);
    VerifyOrQuit(nexus.GetRadioModel().IsTimedMode());

    Node &rx = nexus.CreateNode();
    Node &tx = nexus.CreateNode();

    rx.SetPosition(0.0f, 0.0f);
    tx.SetPosition(10.0f, 0.0f);
    nexus.AdvanceTime(0);

    SuccessOrQuit(otPlatRadioReceive(&rx.GetInstance(), kChannel));

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: On a quiet channel, the idle RSSI is the ambient noise floor");

    VerifyOrQuit(otPlatRadioGetIdleRssi(&rx.GetInstance()) == ClipRssiToInt8(RadioModel::kDefaultNoiseFloorDbm));

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Noise set on the node's radio adds to the ambient floor");

    // -80 dBm and -95 dBm sum to -79.9 dBm.
    rx.mRadio.SetNoiseRssi(-80);
    VerifyOrQuit(otPlatRadioGetIdleRssi(&rx.GetInstance()) == -80);
    VerifyOrQuit(otPlatRadioGetRssi(&rx.GetInstance()) == -80);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: While a receivable frame is on the air, there is no idle reading");

    nexus.GetRadioModel().BeginTx(tx.GetId(), kChannel, tx.mRadio.mTxPower);
    VerifyOrQuit(otPlatRadioGetIdleRssi(&rx.GetInstance()) == OT_RADIO_RSSI_INVALID);
    VerifyOrQuit(otPlatRadioGetRssi(&rx.GetInstance()) > -80);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 4: Once the frame ends, the idle reading returns");

    nexus.GetRadioModel().EndTx(tx.GetId(), kChannel);
    VerifyOrQuit(otPlatRadioGetIdleRssi(&rx.GetInstance()) == -80);
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestNoiseFloorEstimator();
    ot::Nexus::TestNoiseFloorWithChannelScans();
    ot::Nexus::TestNoiseFloorWithChannelChange();
    ot::Nexus::TestNoiseFloorAfterStall();
    ot::Nexus::TestNoiseFloorWithoutIdleRssiCapability();
    ot::Nexus::TestIdleRssiInTimedMode();
#if OPENTHREAD_CONFIG_MAC_FILTER_ENABLE
    ot::Nexus::TestNoiseFloorWithRadioFilter();
#endif
    printf("All tests passed\n");
    return 0;
}
