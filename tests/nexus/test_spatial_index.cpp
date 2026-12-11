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

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdio.h>
#include <unordered_map>
#include <vector>

#include <openthread/link.h>
#include <openthread/platform/radio.h>

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "platform/nexus_prng.hpp"
#include "platform/nexus_radio_model.hpp"
#include "platform/nexus_spatial_index.hpp"

namespace ot {
namespace Nexus {

static std::vector<uint32_t> BruteForceQuery(const std::unordered_map<uint32_t, Position> &aPositions,
                                             const Position                               &aCenter,
                                             double                                        aRadius)
{
    std::vector<uint32_t> expected;
    bool                  unlimited = (aRadius < 0.0) || !std::isfinite(aRadius);

    for (const auto &pair : aPositions)
    {
        if (unlimited)
        {
            expected.push_back(pair.first);
        }
        else
        {
            double dx = aCenter.mX - pair.second.mX;
            double dy = aCenter.mY - pair.second.mY;
            double dz = aCenter.mZ - pair.second.mZ;

            if (std::hypot(dx, dy, dz) <= aRadius)
            {
                expected.push_back(pair.first);
            }
        }
    }

    std::sort(expected.begin(), expected.end());

    return expected;
}

static double NextCoord(Prng &aPrng, double aMin, double aMax)
{
    double fraction = static_cast<double>(aPrng.NextU32()) / static_cast<double>(NumericLimits<uint32_t>::kMax);

    return aMin + (fraction * (aMax - aMin));
}

static void VerifyMatchesBruteForce(const SpatialIndex                           &aIndex,
                                    const std::unordered_map<uint32_t, Position> &aPositions,
                                    const std::vector<Position>                  &aCenters,
                                    const std::vector<double>                    &aRadii)
{
    std::vector<uint32_t> actual;

    VerifyOrQuit(aIndex.GetSize() == aPositions.size());

    for (const Position &center : aCenters)
    {
        for (double radius : aRadii)
        {
            std::vector<uint32_t> expected = BruteForceQuery(aPositions, center, radius);

            aIndex.QueryRadius(center, radius, actual);
            VerifyOrQuit(actual == expected);
        }
    }
}

void TestSpatialIndexBasicAndBruteForce(void)
{
    static constexpr uint32_t kNumNodes = 160;

    SpatialIndex                           defaultIndex;
    SpatialIndex                           clampedIndex(0.25);
    SpatialIndex                           nanIndex(std::numeric_limits<double>::quiet_NaN());
    SpatialIndex                           infIndex(std::numeric_limits<double>::infinity());
    SpatialIndex                           index;
    Prng                                   prng(0x51a71a1ULL);
    std::unordered_map<uint32_t, Position> positions;
    std::vector<uint32_t>                  result;
    std::vector<Position>                  centers;
    std::vector<double>                    radii;

    printf("---------------------------------------------------------------------------------------\n");
    printf("TestSpatialIndexBasicAndBruteForce\n");

    VerifyOrQuit(defaultIndex.GetCellSize() == SpatialIndex::kDefaultCellSize);
    VerifyOrQuit(defaultIndex.GetSize() == 0);
    VerifyOrQuit(clampedIndex.GetCellSize() == SpatialIndex::kMinCellSize);
    VerifyOrQuit(nanIndex.GetCellSize() == SpatialIndex::kDefaultCellSize);
    VerifyOrQuit(infIndex.GetCellSize() == SpatialIndex::kDefaultCellSize);

    result = {1, 2, 3};
    defaultIndex.QueryRadius(Position{0.0, 0.0, 0.0}, 100.0, result);
    VerifyOrQuit(result.empty());

    centers = {
        Position{0.0, 0.0, 0.0},         Position{-160.0, -160.0, 0.0}, Position{160.0, 160.0, 160.0},
        Position{-320.0, 480.0, -160.0}, Position{50.0, -75.0, 25.0},
    };
    radii = {
        0.0,
        1.0,
        50.0,
        160.0,
        250.0,
        500.0,
        2500.0,
        -1.0,
        std::numeric_limits<double>::infinity(),
        std::numeric_limits<double>::quiet_NaN(),
    };

    for (uint32_t id = 0; id < kNumNodes; id++)
    {
        Position pos;

        if (id < 20)
        {
            double boundary = static_cast<double>((static_cast<int32_t>(id % 5) - 2) * 160);

            pos = Position{boundary, boundary, 0.0};
        }
        else if (id < 80)
        {
            pos = Position{NextCoord(prng, -1000.0, 1000.0), NextCoord(prng, -1000.0, 1000.0), 0.0};
        }
        else
        {
            pos = Position{NextCoord(prng, -1000.0, 1000.0), NextCoord(prng, -1000.0, 1000.0),
                           NextCoord(prng, -1000.0, 1000.0)};
        }

        positions[id] = pos;
        index.Upsert(id, pos);
    }

    VerifyMatchesBruteForce(index, positions, centers, radii);

    for (uint32_t id = 0; id < 40; id++)
    {
        Position pos = positions[id];

        pos.mX += 1.0;
        positions[id] = pos;
        index.Upsert(id, pos);
    }

    for (uint32_t id = 40; id < 100; id++)
    {
        Position pos = {NextCoord(prng, -1200.0, 1200.0), NextCoord(prng, -1200.0, 1200.0),
                        NextCoord(prng, -1200.0, 1200.0)};

        positions[id] = pos;
        index.Upsert(id, pos);
    }

    VerifyMatchesBruteForce(index, positions, centers, radii);

    index.Remove(9999);
    VerifyOrQuit(index.GetSize() == positions.size());

    for (uint32_t id = 0; id < kNumNodes; id += 3)
    {
        positions.erase(id);
        index.Remove(id);
    }

    VerifyMatchesBruteForce(index, positions, centers, radii);

    index.SetCellSize(50.0);
    VerifyOrQuit(index.GetCellSize() == 50.0);
    VerifyMatchesBruteForce(index, positions, centers, radii);

    index.SetCellSize(320.0);
    VerifyOrQuit(index.GetCellSize() == 320.0);
    VerifyMatchesBruteForce(index, positions, centers, radii);

    index.SetCellSize(0.0);
    VerifyOrQuit(index.GetCellSize() == SpatialIndex::kMinCellSize);
    VerifyMatchesBruteForce(index, positions, centers, radii);

    index.SetCellSize(std::numeric_limits<double>::quiet_NaN());
    VerifyOrQuit(index.GetCellSize() == SpatialIndex::kMinCellSize);

    index.SetCellSize(std::numeric_limits<double>::infinity());
    VerifyOrQuit(index.GetCellSize() == SpatialIndex::kMinCellSize);

    index.Clear();
    VerifyOrQuit(index.GetSize() == 0);
    index.QueryRadius(Position{0.0, 0.0, 0.0}, -1.0, result);
    VerifyOrQuit(result.empty());
}

void TestSpatialIndexExtremeCoordinates(void)
{
    SpatialIndex                           index(160.0);
    std::unordered_map<uint32_t, Position> positions;
    std::vector<uint32_t>                  result;
    std::vector<Position>                  centers;
    std::vector<double>                    radii;
    double                                 nearInt32MaxPos = static_cast<double>(NumericLimits<int32_t>::kMax) * 160.0;

    printf("---------------------------------------------------------------------------------------\n");
    printf("TestSpatialIndexExtremeCoordinates\n");

    positions[1] = Position{0.0, 0.0, 0.0};
    positions[2] = Position{10.0, 0.0, 0.0};
    positions[3] = Position{1.0e15, -1.0e15, 0.0};
    positions[4] = Position{1.0e15 + 5.0, -1.0e15, 0.0};
    positions[5] = Position{1.0e200, 0.0, 0.0};
    positions[6] = Position{3.0e200, 0.0, 0.0};
    positions[7] = Position{nearInt32MaxPos, 0.0, 0.0};

    for (const auto &pair : positions)
    {
        index.Upsert(pair.first, pair.second);
    }

    centers = {
        Position{0.0, 0.0, 0.0},
        Position{1.0e15, -1.0e15, 0.0},
        Position{nearInt32MaxPos, 0.0, 0.0},
    };
    radii = {
        10.0, 500.0, 1.5e200, std::numeric_limits<double>::max(), -1.0, std::numeric_limits<double>::infinity(),
    };

    VerifyMatchesBruteForce(index, positions, centers, radii);

    index.QueryRadius(Position{0.0, 0.0, 0.0}, 1.5e200, result);
    VerifyOrQuit(result == std::vector<uint32_t>({1, 2, 3, 4, 5, 7}));

    index.Upsert(3, Position{20.0, 0.0, 0.0});
    positions[3] = Position{20.0, 0.0, 0.0};
    index.Upsert(2, Position{-1.0e18, 0.0, 0.0});
    positions[2] = Position{-1.0e18, 0.0, 0.0};
    VerifyMatchesBruteForce(index, positions, centers, radii);

    index.Remove(2);
    positions.erase(2);
    index.Remove(4);
    positions.erase(4);
    index.Remove(5);
    positions.erase(5);
    index.Remove(6);
    positions.erase(6);

    VerifyMatchesBruteForce(index, positions, centers, radii);

    index.SetCellSize(1.0);
    VerifyMatchesBruteForce(index, positions, centers, radii);

    index.SetCellSize(1000.0);
    VerifyMatchesBruteForce(index, positions, centers, radii);

    index.QueryRadius(Position{std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0}, 100.0, result);
    VerifyOrQuit(result.empty());

    index.Clear();
    for (uint32_t id = 0; id < 20; id++)
    {
        index.Upsert(id, Position{nearInt32MaxPos - (static_cast<double>(id) * 10.0), 0.0, 0.0});
    }

    index.SetCellSize(160.0);
    index.QueryRadius(Position{nearInt32MaxPos - 50.0, 0.0, 0.0}, 50.0, result);
    VerifyOrQuit(result == std::vector<uint32_t>({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10}));

    index.Clear();
    positions.clear();

    for (uint32_t id = 0; id < 80; id++)
    {
        Position pos = {1000.0 + (static_cast<double>(id) * 10.0), 0.0, 0.0};

        positions[id] = pos;
        index.Upsert(id, pos);
    }

    positions[100] = Position{-1.0e-14, 0.0, 0.0};
    positions[101] = Position{160.0 - std::ldexp(1.0, -45), 0.0, 0.0};
    positions[102] = Position{-1.0e-300, 0.0, 0.0};
    positions[103] = Position{1.0e-170, 0.0, 0.0};
    positions[104] = Position{0.0, 0.0, 0.0};

    for (uint32_t id = 100; id <= 104; id++)
    {
        index.Upsert(id, positions[id]);
    }

    VerifyMatchesBruteForce(index, positions,
                            {Position{160.0, 0.0, 0.0}, Position{480.0, 0.0, 0.0}, Position{0.0, 0.0, 0.0}},
                            {0.0, 1.0e-200, 160.0, 320.0});

    index.QueryRadius(Position{160.0, 0.0, 0.0}, 160.0, result);
    VerifyOrQuit(std::find(result.begin(), result.end(), 100U) != result.end());

    index.QueryRadius(Position{480.0, 0.0, 0.0}, 320.0, result);
    VerifyOrQuit(std::find(result.begin(), result.end(), 101U) != result.end());

    index.QueryRadius(Position{0.0, 0.0, 0.0}, 0.0, result);
    VerifyOrQuit(result == std::vector<uint32_t>({104}));

    index.QueryRadius(Position{0.0, 0.0, 0.0}, 1.0e-200, result);
    VerifyOrQuit(result == std::vector<uint32_t>({102, 104}));
}

void TestCoreSpatialIndexSync(void)
{
    Core                  nexus;
    std::vector<uint32_t> candidates;

    Log("---------------------------------------------------------------------------------------");
    Log("TestCoreSpatialIndexSync");

    VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 0);

    {
        Node &node0 = nexus.CreateNode();
        Node &node1 = nexus.CreateNode();

        VerifyOrQuit(node0.GetPositionX() == 0.0f);
        VerifyOrQuit(node0.GetPositionY() == 0.0f);
        VerifyOrQuit(node0.GetPositionZ() == 0.0f);
        VerifyOrQuit(node0.GetRadioRange() == 0.0f);
        VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 2);

        nexus.GetSpatialIndex().QueryRadius(Position{0.0, 0.0, 0.0}, 1.0, candidates);
        VerifyOrQuit(candidates == std::vector<uint32_t>({node0.GetId(), node1.GetId()}));

        node0.SetPosition(10.0f, 20.0f);
        VerifyOrQuit(node0.GetPositionX() == 10.0f);
        VerifyOrQuit(node0.GetPositionY() == 20.0f);
        VerifyOrQuit(node0.GetPositionZ() == 0.0f);

        node1.SetPosition(10.0f, 20.0f, 500.0f);
        VerifyOrQuit(node1.GetPositionX() == 10.0f);
        VerifyOrQuit(node1.GetPositionY() == 20.0f);
        VerifyOrQuit(node1.GetPositionZ() == 500.0f);

        nexus.GetSpatialIndex().QueryRadius(Position{10.0, 20.0, 0.0}, 10.0, candidates);
        VerifyOrQuit(candidates == std::vector<uint32_t>({node0.GetId()}));

        nexus.GetSpatialIndex().QueryRadius(Position{10.0, 20.0, 500.0}, 10.0, candidates);
        VerifyOrQuit(candidates == std::vector<uint32_t>({node1.GetId()}));

        node0.SetRadioRange(75.0f);
        VerifyOrQuit(node0.GetRadioRange() == 75.0f);

        node0.SetPosition(10.0f, 20.0f, 30.0f);
        node0.Reset();
        VerifyOrQuit(node0.GetPositionX() == 10.0f);
        VerifyOrQuit(node0.GetPositionY() == 20.0f);
        VerifyOrQuit(node0.GetPositionZ() == 30.0f);
        VerifyOrQuit(node0.GetRadioRange() == 75.0f);
        nexus.GetSpatialIndex().QueryRadius(Position{10.0, 20.0, 30.0}, 1.0, candidates);
        VerifyOrQuit(candidates == std::vector<uint32_t>({node0.GetId()}));

        node0.SetRadioRange(-10.0f);
        VerifyOrQuit(node0.GetRadioRange() == 0.0f);

        node0.SetRadioRange(std::numeric_limits<float>::quiet_NaN());
        VerifyOrQuit(node0.GetRadioRange() == 0.0f);

        node0.SetRadioRange(std::numeric_limits<float>::infinity());
        VerifyOrQuit(node0.GetRadioRange() == 0.0f);
    }

    nexus.Reset();
    VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 0);
}

void Test3dRssiAndRadioRange(void)
{
    Core   nexus;
    Node  &txNode = nexus.CreateNode();
    Node  &rxNode = nexus.CreateNode();
    double maxDist;

    Log("---------------------------------------------------------------------------------------");
    Log("Test3dRssiAndRadioRange");

    txNode.SetPosition(0.0f, 0.0f, 0.0f);
    rxNode.SetPosition(0.0f, 0.0f, 100.0f);

    VerifyOrQuit(RadioModel::CalculateRssi(txNode, rxNode) == -80);
    VerifyOrQuit(!RadioModel::ShouldDropPacket(RadioModel::CalculateRssi(txNode, rxNode)));

    rxNode.SetPosition(30.0f, 40.0f, 120.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(txNode, rxNode) == -82);

    rxNode.SetPosition(0.0f, 0.0f, 1050.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(txNode, rxNode) == -100);
    VerifyOrQuit(!RadioModel::ShouldDropPacket(RadioModel::CalculateRssi(txNode, rxNode)));

    maxDist = RadioModel::GetMaxReachableDistance(txNode);
    VerifyOrQuit((maxDist >= 1059.25) && (maxDist < 1065.0));

    rxNode.SetPosition(0.0f, 0.0f, 1100.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(txNode, rxNode) == -101);
    VerifyOrQuit(RadioModel::ShouldDropPacket(RadioModel::CalculateRssi(txNode, rxNode)));

    txNode.SetRadioRange(50.0f);
    maxDist = RadioModel::GetMaxReachableDistance(txNode);
    VerifyOrQuit((maxDist >= 50.0) && (maxDist < 55.0));

    rxNode.SetPosition(30.0f, 40.0f, 0.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(txNode, rxNode) == -74);
    VerifyOrQuit(!RadioModel::ShouldDropPacket(RadioModel::CalculateRssi(txNode, rxNode)));

    rxNode.SetPosition(0.0f, 0.0f, 50.1f);
    VerifyOrQuit(RadioModel::CalculateRssi(txNode, rxNode) == RadioModel::kRssiOutOfRange);
    VerifyOrQuit(RadioModel::ShouldDropPacket(RadioModel::CalculateRssi(txNode, rxNode)));

    txNode.SetRadioRange(0.5f);
    rxNode.SetPosition(0.0f, 0.0f, 0.3f);
    VerifyOrQuit(RadioModel::CalculateRssi(txNode, rxNode) == -40);
    VerifyOrQuit(!RadioModel::ShouldDropPacket(RadioModel::CalculateRssi(txNode, rxNode)));

    rxNode.SetPosition(0.0f, 0.0f, 0.8f);
    VerifyOrQuit(RadioModel::CalculateRssi(txNode, rxNode) == RadioModel::kRssiOutOfRange);
    VerifyOrQuit(RadioModel::ShouldDropPacket(RadioModel::CalculateRssi(txNode, rxNode)));

    txNode.SetRadioRange(0.0f);
    SuccessOrQuit(otPlatRadioSetTransmitPower(&txNode.GetInstance(), -25));
    maxDist = RadioModel::GetMaxReachableDistance(txNode);
    VerifyOrQuit((maxDist >= 59.5) && (maxDist < 65.0));

    rxNode.SetPosition(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(txNode, rxNode) == RadioModel::kRssiOutOfRange);
    VerifyOrQuit(RadioModel::ShouldDropPacket(RadioModel::CalculateRssi(txNode, rxNode)));
}

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
static void HandlePromiscuousFrame(const otRadioFrame *aFrame, bool aIsTx, void *aContext)
{
    OT_UNUSED_VARIABLE(aFrame);

    uint32_t *rxCount = static_cast<uint32_t *>(aContext);

    if (!aIsTx)
    {
        (*rxCount)++;
    }
}

void Test3dPositionAndRadioRangeDelivery(void)
{
    static constexpr uint32_t kFormNetworkTime = 13 * 1000;
    static constexpr uint32_t kAttachTime      = 20 * 1000;

    Core         nexus;
    Node        &leader = nexus.CreateNode();
    Node        &fed    = nexus.CreateNode();
    Ip6::Address leaderMleid;
    Ip6::Address fedMleid;

    Log("---------------------------------------------------------------------------------------");
    Log("Test3dPositionAndRadioRangeDelivery");

    leader.SetName("LEADER");
    fed.SetName("FED");

    leader.SetPosition(0.0f, 0.0f, 0.0f);
    fed.SetPosition(0.0f, 0.0f, 100.0f);

    nexus.AdvanceTime(0);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    fed.Join(leader, Node::kAsFed);
    nexus.AdvanceTime(kAttachTime);
    VerifyOrQuit(fed.Get<Mle::Mle>().IsChild());

    leaderMleid = leader.Get<Mle::Mle>().GetMeshLocalEid();
    fedMleid    = fed.Get<Mle::Mle>().GetMeshLocalEid();

    nexus.SendAndVerifyEchoRequest(fed, leaderMleid);
    nexus.SendAndVerifyEchoRequest(leader, fedMleid);

    fed.SetPosition(0.0f, 0.0f, 1050.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(fed, leader) == -100);
    nexus.SendAndVerifyEchoRequest(fed, leaderMleid);
    nexus.SendAndVerifyEchoRequest(leader, fedMleid);

    fed.SetPosition(0.0f, 0.0f, 1100.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(fed, leader) == -101);
    nexus.SendAndVerifyNoEchoResponse(fed, leaderMleid);
    nexus.SendAndVerifyNoEchoResponse(leader, fedMleid);

    fed.SetPosition(0.0f, 0.0f, 100.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(fed, leader) == -80);
    nexus.SendAndVerifyEchoRequest(fed, leaderMleid);
    nexus.SendAndVerifyEchoRequest(leader, fedMleid);

    fed.SetRadioRange(50.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(fed, leader) == RadioModel::kRssiOutOfRange);
    VerifyOrQuit(RadioModel::CalculateRssi(leader, fed) == -80);
    nexus.SendAndVerifyNoEchoResponse(fed, leaderMleid);
    nexus.SendAndVerifyNoEchoResponse(leader, fedMleid);

    fed.SetRadioRange(100.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(fed, leader) == -80);
    nexus.SendAndVerifyEchoRequest(fed, leaderMleid);
    nexus.SendAndVerifyEchoRequest(leader, fedMleid);

    leader.SetRadioRange(50.0f);
    fed.SetRadioRange(150.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(leader, fed) == RadioModel::kRssiOutOfRange);
    VerifyOrQuit(RadioModel::CalculateRssi(fed, leader) == -80);
    nexus.SendAndVerifyNoEchoResponse(leader, fedMleid);
    nexus.SendAndVerifyNoEchoResponse(fed, leaderMleid);

    leader.SetRadioRange(0.0f);
    VerifyOrQuit(RadioModel::CalculateRssi(leader, fed) == -80);
    nexus.SendAndVerifyEchoRequest(leader, fedMleid);
    nexus.SendAndVerifyEchoRequest(fed, leaderMleid);
}

void TestSpatialGridAndPromiscuousDelivery(void)
{
    static constexpr uint32_t kNumExtraNodes   = 16;
    static constexpr uint32_t kFormNetworkTime = 13 * 1000;
    static constexpr uint32_t kAttachTime      = 20 * 1000;

    Core         nexus;
    Node        &leader          = nexus.CreateNode();
    Node        &fed             = nexus.CreateNode();
    Node        &promiscuousNear = nexus.CreateNode();
    Node        &promiscuousFar  = nexus.CreateNode();
    Ip6::Address leaderMleid;
    Ip6::Address fedMleid;
    uint8_t      channel;
    uint32_t     nearRxCount = 0;
    uint32_t     farRxCount  = 0;

    Log("---------------------------------------------------------------------------------------");
    Log("TestSpatialGridAndPromiscuousDelivery");

    leader.SetName("LEADER");
    fed.SetName("FED");
    promiscuousNear.SetName("SNIFFER_NEAR");
    promiscuousFar.SetName("SNIFFER_FAR");

    leader.SetPosition(0.0f, 0.0f, 0.0f);
    fed.SetPosition(50.0f, 0.0f, 0.0f);
    promiscuousNear.SetPosition(0.0f, 50.0f, 0.0f);
    promiscuousFar.SetPosition(0.0f, 150.0f, 0.0f);

    leader.SetRadioRange(100.0f);
    fed.SetRadioRange(100.0f);

    for (uint32_t i = 0; i < kNumExtraNodes; i++)
    {
        Node &extra = nexus.CreateNode();

        extra.SetPosition(500.0f + (static_cast<float>(i) * 200.0f), 0.0f, 0.0f);
        extra.SetRadioRange(100.0f);
    }

    nexus.AdvanceTime(0);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    fed.Join(leader, Node::kAsFed);
    nexus.AdvanceTime(kAttachTime);
    VerifyOrQuit(fed.Get<Mle::Mle>().IsChild());

    channel = leader.Get<Mac::Mac>().GetPanChannel();

    SuccessOrQuit(otLinkSetChannel(&promiscuousNear.GetInstance(), channel));
    SuccessOrQuit(otLinkSetEnabled(&promiscuousNear.GetInstance(), true));
    SuccessOrQuit(otLinkSetPromiscuous(&promiscuousNear.GetInstance(), true));
    otLinkSetPcapCallback(&promiscuousNear.GetInstance(), HandlePromiscuousFrame, &nearRxCount);

    SuccessOrQuit(otLinkSetChannel(&promiscuousFar.GetInstance(), channel));
    SuccessOrQuit(otLinkSetEnabled(&promiscuousFar.GetInstance(), true));
    SuccessOrQuit(otLinkSetPromiscuous(&promiscuousFar.GetInstance(), true));
    otLinkSetPcapCallback(&promiscuousFar.GetInstance(), HandlePromiscuousFrame, &farRxCount);

    leaderMleid = leader.Get<Mle::Mle>().GetMeshLocalEid();
    fedMleid    = fed.Get<Mle::Mle>().GetMeshLocalEid();

    nearRxCount = 0;
    farRxCount  = 0;

    nexus.SendAndVerifyEchoRequest(fed, leaderMleid);
    nexus.SendAndVerifyEchoRequest(leader, fedMleid);

    VerifyOrQuit(nearRxCount > 0);
    VerifyOrQuit(farRxCount == 0);

    promiscuousFar.SetPosition(0.0f, 60.0f, 0.0f);
    nexus.SendAndVerifyEchoRequest(fed, leaderMleid);
    VerifyOrQuit(farRxCount > 0);

    fed.SetPosition(150.0f, 0.0f, 0.0f);
    nexus.SendAndVerifyNoEchoResponse(fed, leaderMleid);
    nexus.SendAndVerifyNoEchoResponse(leader, fedMleid);
}
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestSpatialIndexBasicAndBruteForce();
    ot::Nexus::TestSpatialIndexExtremeCoordinates();
    ot::Nexus::TestCoreSpatialIndexSync();
    ot::Nexus::Test3dRssiAndRadioRange();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    ot::Nexus::Test3dPositionAndRadioRangeDelivery();
    ot::Nexus::TestSpatialGridAndPromiscuousDelivery();
#endif
    printf("All tests passed\n");
    return 0;
}
