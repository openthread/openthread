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

#include <cmath>
#include <limits>
#include <stdio.h>

#include <openthread/link.h>
#include <openthread/platform/radio.h>

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "platform/nexus_prng.hpp"
#include "platform/nexus_radio_model.hpp"
#include "platform/nexus_rf_ber.hpp"
#include "platform/nexus_rf_fading.hpp"
#include "utils/channel_monitor.hpp"

namespace ot {
namespace Nexus {

static constexpr double kEpsilon = 1e-6;

static bool ApproxEqual(double aFirst, double aSecond, double aTolerance = kEpsilon)
{
    return std::abs(aFirst - aSecond) <= aTolerance;
}

static void TestPrngDistributions(void)
{
    static constexpr uint32_t kSampleCount = 10000;
    static constexpr uint64_t kSeedA       = 0x123456789abcdef0ULL;
    static constexpr uint64_t kSeedB       = 0x0fedcba987654321ULL;

    Prng   prngA(kSeedA);
    Prng   prngB(kSeedA);
    Prng   prngDiff(kSeedB);
    double sumUnit    = 0.0;
    double sumGauss   = 0.0;
    double sumGaussSq = 0.0;
    double sumExp     = 0.0;
    double meanGauss;
    double varGauss;
    double meanExp;

    printf("---------------------------------------------------------------------------------------\n");
    printf("TestPrngDistributions\n");

    for (uint32_t i = 0; i < kSampleCount; i++)
    {
        double uA = prngA.NextUnitDouble();
        double uB = prngB.NextUnitDouble();

        VerifyOrQuit(std::isfinite(uA));
        VerifyOrQuit((uA >= 0.0) && (uA < 1.0));
        VerifyOrQuit(uA == uB);
        sumUnit += uA;
    }

    VerifyOrQuit(ApproxEqual(sumUnit / static_cast<double>(kSampleCount), 0.5, 0.03));

    prngA.Seed(kSeedA);
    prngB.Seed(kSeedA);

    for (uint32_t i = 0; i < kSampleCount; i++)
    {
        double gA = prngA.NextGaussian();
        double gB = prngB.NextGaussian();

        VerifyOrQuit(std::isfinite(gA));
        VerifyOrQuit(gA == gB);
        sumGauss += gA;
        sumGaussSq += (gA * gA);
    }

    meanGauss = sumGauss / static_cast<double>(kSampleCount);
    varGauss  = (sumGaussSq / static_cast<double>(kSampleCount)) - (meanGauss * meanGauss);

    VerifyOrQuit(ApproxEqual(meanGauss, 0.0, 0.05));
    VerifyOrQuit(ApproxEqual(varGauss, 1.0, 0.08));

    {
        Prng   reseedPrng(kSeedA);
        double firstSample = reseedPrng.NextGaussian();

        reseedPrng.Seed(kSeedA);
        VerifyOrQuit(reseedPrng.NextGaussian() == firstSample);
    }

    prngA.Seed(kSeedA);
    prngB.Seed(kSeedA);

    for (uint32_t i = 0; i < kSampleCount; i++)
    {
        double eA = prngA.NextExponential();
        double eB = prngB.NextExponential();

        VerifyOrQuit(std::isfinite(eA));
        VerifyOrQuit(eA > 0.0);
        VerifyOrQuit(eA == eB);
        sumExp += eA;
    }

    meanExp = sumExp / static_cast<double>(kSampleCount);
    VerifyOrQuit(ApproxEqual(meanExp, 1.0, 0.05));

    prngA.Seed(kSeedA);
    VerifyOrQuit(prngA.NextUnitDouble() != prngDiff.NextUnitDouble());
}

static void TestInstantDefaultEquivalence(void)
{
    static constexpr float  kPositions[][3] = {{0.0f, 0.0f, 0.0f},   {10.0f, 0.0f, 0.0f},   {30.0f, 40.0f, 120.0f},
                                               {100.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1050.0f}, {0.0f, 0.0f, 1100.0f}};
    static constexpr int8_t kTxPowers[]     = {-25, 0, 8};
    static constexpr float  kRanges[]       = {0.0f, 50.0f, 200.0f};

    Core       nexus;
    Node      &txNode = nexus.CreateNode();
    Node      &rxNode = nexus.CreateNode();
    RadioModel model;

    Log("---------------------------------------------------------------------------------------");
    Log("TestInstantDefaultEquivalence");

    VerifyOrQuit(model.GetPreset() == RadioModel::kInstantDefault);
    VerifyOrQuit(!model.IsTimedMode());
    VerifyOrQuit(nexus.GetRadioModel().GetPreset() == RadioModel::kInstantDefault);
    VerifyOrQuit(!nexus.GetRadioModel().IsTimedMode());

    txNode.SetPosition(0.0f, 0.0f, 0.0f);

    for (int8_t txPower : kTxPowers)
    {
        SuccessOrQuit(otPlatRadioSetTransmitPower(&txNode.GetInstance(), txPower));

        for (float range : kRanges)
        {
            txNode.SetRadioRange(range);
            VerifyOrQuit(model.GetMaxSearchRadius(txNode) == RadioModel::GetMaxReachableDistance(txNode));

            for (const auto &pos : kPositions)
            {
                int16_t legacyRssi;
                int16_t modelRssi;

                rxNode.SetPosition(pos[0], pos[1], pos[2]);

                legacyRssi = RadioModel::CalculateRssi(txNode, rxNode);
                modelRssi  = model.ComputeRssi(txNode, rxNode);

                VerifyOrQuit(modelRssi == legacyRssi);
                VerifyOrQuit(model.ShouldDropPacket(txNode, rxNode, modelRssi) ==
                             RadioModel::ShouldDropPacket(legacyRssi));
            }
        }
    }

    rxNode.SetPosition(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
    VerifyOrQuit(model.ComputeRssi(txNode, rxNode) == RadioModel::kRssiOutOfRange);
    VerifyOrQuit(model.ShouldDropPacket(txNode, rxNode, RadioModel::kRssiOutOfRange));
}

static void TestPresetsAndPathlossCurves(void)
{
    Core               nexus;
    Node              &txNode = nexus.CreateNode();
    Node              &rxNode = nexus.CreateNode();
    RadioModel        &model  = nexus.GetRadioModel();
    RadioModel::Params ituParams;
    RadioModel::Params gppParams;
    RadioModel::Params outdoorParams;
    double             rssiNear;
    double             rssiMid;
    double             rssiFar;
    double             rssiNlos;
    double             rssiOutdoorFar;

    Log("---------------------------------------------------------------------------------------");
    Log("TestPresetsAndPathlossCurves");

    ituParams     = RadioModel::Params::FromPreset(RadioModel::kIdealRssi);
    gppParams     = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);
    outdoorParams = RadioModel::Params::FromPreset(RadioModel::kOutdoor);

    VerifyOrQuit(ApproxEqual(ComputeIndoorRssiItu(0.0, 0.0, ituParams), 0.0));
    VerifyOrQuit(ApproxEqual(ComputeIndoorRssiItu(0.05, 5.0, ituParams), 5.0));
    rssiNear = ComputeIndoorRssiItu(10.0, 0.0, ituParams);
    rssiMid  = ComputeIndoorRssiItu(100.0, 0.0, ituParams);
    rssiFar  = ComputeIndoorRssiItu(1000.0, 0.0, ituParams);
    VerifyOrQuit(ApproxEqual(rssiNear, -39.60, 0.02));
    VerifyOrQuit(ApproxEqual(rssiMid, -69.60, 0.02));
    VerifyOrQuit(ApproxEqual(rssiFar, -99.60, 0.02));
    VerifyOrQuit((rssiNear > rssiMid) && (rssiMid > rssiFar));

    VerifyOrQuit(ComputeIndoorRssiItu(-1.0, 0.0, ituParams) == RadioModel::kRssiMinusInfinityDbm);
    VerifyOrQuit(ComputeIndoorRssiItu(std::numeric_limits<double>::quiet_NaN(), 0.0, ituParams) ==
                 RadioModel::kRssiMinusInfinityDbm);
    VerifyOrQuit(ComputeIndoorRssiItu(std::numeric_limits<double>::infinity(), 0.0, ituParams) ==
                 RadioModel::kRssiMinusInfinityDbm);

    VerifyOrQuit(ApproxEqual(ComputeIndoorRssi3gpp(0.0, 0.0, gppParams), 0.0));
    rssiNear = ComputeIndoorRssi3gpp(10.0, 0.0, gppParams);
    VerifyOrQuit(ApproxEqual(rssiNear, -40.0, 0.02));
    rssiNlos = ComputeIndoorRssi3gpp(100.0, 0.0, gppParams);
    VerifyOrQuit(ApproxEqual(rssiNlos, -65.07, 0.05));
    VerifyOrQuit(rssiNear > rssiNlos);

    rssiOutdoorFar = ComputeIndoorRssi3gpp(20.0, 0.0, outdoorParams);
    VerifyOrQuit(ApproxEqual(rssiOutdoorFar, -57.3, 0.05));
    VerifyOrQuit(rssiOutdoorFar > rssiNlos);

    VerifyOrQuit(ComputeIndoorRssi3gpp(-5.0, 0.0, gppParams) == RadioModel::kRssiMinusInfinityDbm);
    VerifyOrQuit(ComputeIndoorRssi3gpp(std::numeric_limits<double>::quiet_NaN(), 0.0, gppParams) ==
                 RadioModel::kRssiMinusInfinityDbm);

    txNode.SetPosition(0.0f, 0.0f, 0.0f);
    rxNode.SetPosition(50.0f, 0.0f, 0.0f);
    txNode.SetRadioRange(100.0f);

    model.SetPreset(RadioModel::kIdeal);
    VerifyOrQuit(model.GetPreset() == RadioModel::kIdeal);
    VerifyOrQuit(!model.IsTimedMode());
    VerifyOrQuit(model.ComputeRssi(txNode, rxNode) == -60);
    VerifyOrQuit(!model.ShouldDropPacket(txNode, rxNode, -60));
    VerifyOrQuit((model.GetMaxSearchRadius(txNode) >= 100.0) && (model.GetMaxSearchRadius(txNode) <= 102.0));

    rxNode.SetPosition(120.0f, 0.0f, 0.0f);
    VerifyOrQuit(model.ComputeRssi(txNode, rxNode) == RadioModel::kRssiOutOfRange);
    VerifyOrQuit(model.ShouldDropPacket(txNode, rxNode, RadioModel::kRssiOutOfRange));

    txNode.SetRadioRange(0.0f);
    VerifyOrQuit(model.GetMaxSearchRadius(txNode) < 0.0);
    VerifyOrQuit(model.ComputeRssi(txNode, rxNode) == -60);
    VerifyOrQuit(!model.ShouldDropPacket(txNode, rxNode, -60));

    model.SetPreset(RadioModel::kIdealRssi);
    VerifyOrQuit(model.GetPreset() == RadioModel::kIdealRssi);
    VerifyOrQuit(!model.IsTimedMode());
    txNode.SetRadioRange(150.0f);
    rxNode.SetPosition(100.0f, 0.0f, 0.0f);
    VerifyOrQuit(model.ComputeRssi(txNode, rxNode) == -70);
    VerifyOrQuit(!model.ShouldDropPacket(txNode, rxNode, -70));

    rxNode.SetPosition(160.0f, 0.0f, 0.0f);
    VerifyOrQuit(model.ComputeRssi(txNode, rxNode) == RadioModel::kRssiOutOfRange);
    VerifyOrQuit(model.ShouldDropPacket(txNode, rxNode, RadioModel::kRssiOutOfRange));

    model.SetPreset(RadioModel::kMutualInterference);
    VerifyOrQuit(model.GetPreset() == RadioModel::kMutualInterference);
    VerifyOrQuit(model.IsTimedMode());
    VerifyOrQuit(model.GetMaxSearchRadius(txNode) < 0.0);
    VerifyOrQuit(model.ComputeRssi(txNode, rxNode) != RadioModel::kRssiOutOfRange);
    VerifyOrQuit(model.ShouldDropPacket(txNode, rxNode, -100));
    VerifyOrQuit(!model.ShouldDropPacket(txNode, rxNode, -99));

    model.SetPreset(RadioModel::kMidisc);
    VerifyOrQuit(model.GetPreset() == RadioModel::kMidisc);
    VerifyOrQuit(model.IsTimedMode());
    txNode.SetRadioRange(150.0f);
    VerifyOrQuit((model.GetMaxSearchRadius(txNode) >= 150.0) && (model.GetMaxSearchRadius(txNode) <= 152.0));
    rxNode.SetPosition(160.0f, 0.0f, 0.0f);
    VerifyOrQuit(model.ComputeRssi(txNode, rxNode) == RadioModel::kRssiOutOfRange);
    VerifyOrQuit(model.ShouldDropPacket(txNode, rxNode, RadioModel::kRssiOutOfRange));
    rxNode.SetPosition(50.0f, 0.0f, 0.0f);
    VerifyOrQuit(model.ComputeRssi(txNode, rxNode) != RadioModel::kRssiOutOfRange);

    model.SetPreset(RadioModel::kOutdoor);
    VerifyOrQuit(model.GetPreset() == RadioModel::kOutdoor);
    VerifyOrQuit(model.IsTimedMode());
    VerifyOrQuit(model.GetMaxSearchRadius(txNode) < 0.0);
    VerifyOrQuit(model.ComputeRssi(txNode, rxNode) != RadioModel::kRssiOutOfRange);

    {
        RadioModel::Params noFadeParams = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);

        noFadeParams.mShadowFadingSigmaDb  = 0.0;
        noFadeParams.mTimeFadingSigmaMaxDb = 0.0;
        model.SetParams(noFadeParams);
        VerifyOrQuit(model.GetMaxSearchRadius(txNode) > 0.0);

        noFadeParams.mRssiMinDbm = -80.0;
        model.SetParams(noFadeParams);
        VerifyOrQuit(model.GetMaxSearchRadius(txNode) < 0.0);

        noFadeParams.mRssiMinDbm        = RadioModel::kRssiMinDbm;
        noFadeParams.mNoiseFloorDbm     = -110.0;
        noFadeParams.mSnrMinThresholdDb = -4.0;
        model.SetParams(noFadeParams);
        VerifyOrQuit(model.ShouldDropPacket(txNode, rxNode, -101));
        VerifyOrQuit(!model.ShouldDropPacket(txNode, rxNode, -100));

        noFadeParams.mNoiseFloorDbm = std::numeric_limits<double>::quiet_NaN();
        model.SetParams(noFadeParams);
        VerifyOrQuit(model.ShouldDropPacket(txNode, rxNode, -60));
        VerifyOrQuit(model.GetMaxSearchRadius(txNode) < 0.0);
        VerifyOrQuit(model.SampleChannelRssi(rxNode, 11, nexus) == RadioModel::kRssiMinusInfinityDbm);

        noFadeParams             = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);
        noFadeParams.mRssiMinDbm = -50.0;
        noFadeParams.mRssiMaxDbm = -80.0;
        model.SetParams(noFadeParams);
        VerifyOrQuit(model.ComputeRssi(txNode, rxNode) == RadioModel::kRssiOutOfRange);

        noFadeParams               = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);
        noFadeParams.mMeterPerUnit = -1.0;
        model.SetParams(noFadeParams);
        VerifyOrQuit(model.ComputeRssi(txNode, rxNode) == RadioModel::kRssiOutOfRange);

        noFadeParams             = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);
        noFadeParams.mExponentDb = std::numeric_limits<double>::quiet_NaN();
        model.SetParams(noFadeParams);
        VerifyOrQuit(model.ComputeRssi(txNode, rxNode) == RadioModel::kRssiOutOfRange);

        noFadeParams                     = RadioModel::Params::FromPreset(RadioModel::kInstantDefault);
        noFadeParams.mEnableInterference = true;
        model.SetParams(noFadeParams);
        VerifyOrQuit(!model.IsTimedMode());
        VerifyOrQuit(model.SampleChannelRssi(rxNode, 11, nexus) == RadioModel::kRssiMinusInfinityDbm);
    }
}

static void TestFadingAndRssiHelpers(void)
{
    static constexpr uint64_t kSeed1 = 101;
    static constexpr uint64_t kSeed2 = 202;

    FadingModel         fadingA(kSeed1);
    FadingModel         fadingB(kSeed1);
    FadingModel         fadingDiff(kSeed2);
    FadingModel::Params params{0.10, 8.03, 4.0, 150.0};
    Position            posA{10.0, 20.0, 5.0};
    Position            posB{80.0, -30.0, 15.0};
    double              fadeAB;
    double              fadeBA;
    double              fadeInitial;
    double              fadeLater;
    bool                changed = false;

    printf("---------------------------------------------------------------------------------------\n");
    printf("TestFadingAndRssiHelpers\n");

    VerifyOrQuit(ClipRssiToInt8(-60.4) == -60);
    VerifyOrQuit(ClipRssiToInt8(-60.6) == -61);
    VerifyOrQuit(ClipRssiToInt8(-127.0) == -127);
    VerifyOrQuit(ClipRssiToInt8(-200.0) == -127);
    VerifyOrQuit(ClipRssiToInt8(127.0) == 127);
    VerifyOrQuit(ClipRssiToInt8(200.0) == 127);
    VerifyOrQuit(ClipRssiToInt8(-std::numeric_limits<double>::infinity()) == -127);
    VerifyOrQuit(ClipRssiToInt8(std::numeric_limits<double>::infinity()) == 127);
    VerifyOrQuit(ClipRssiToInt8(std::numeric_limits<double>::quiet_NaN()) == -127);

    fadeAB = fadingA.ComputeFadingDb(posA, posB, params);
    fadeBA = fadingA.ComputeFadingDb(posB, posA, params);
    VerifyOrQuit(std::isfinite(fadeAB));
    VerifyOrQuit(fadeAB == fadeBA);
    VerifyOrQuit(fadingA.GetCacheSize() == 1);

    VerifyOrQuit(fadingB.ComputeFadingDb(posB, posA, params) == fadeAB);
    VerifyOrQuit(fadingDiff.ComputeFadingDb(posA, posB, params) != fadeAB);

    fadeInitial = fadeAB;
    fadingA.Reset(kSeed1);
    VerifyOrQuit(fadingA.GetCacheSize() == 0);
    VerifyOrQuit(fadingA.ComputeFadingDb(posA, posB, params) == fadeInitial);

    for (uint64_t step = 1; step <= 20; step++)
    {
        fadingA.AdvanceTime(step * 100ULL * 1000000ULL);
        fadeLater = fadingA.ComputeFadingDb(posA, posB, params);
        VerifyOrQuit(std::isfinite(fadeLater));

        if (fadeLater != fadeInitial)
        {
            changed = true;
            break;
        }
    }
    VerifyOrQuit(changed);

    {
        Core               nexus;
        Node              &node1 = nexus.CreateNode();
        Node              &node2 = nexus.CreateNode();
        RadioModel        &model = nexus.GetRadioModel();
        RadioModel::Params customParams;
        int16_t            rssiWithFade;
        int16_t            rssiNoFade;

        node1.SetPosition(0.0f, 0.0f, 0.0f);
        node2.SetPosition(100.0f, 0.0f, 0.0f);

        nexus.SetRandomSeed(kSeed1);
        customParams                       = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);
        customParams.mShadowFadingSigmaDb  = 12.0;
        customParams.mTimeFadingSigmaMaxDb = 0.0;
        model.SetParams(customParams);
        rssiWithFade = model.ComputeRssi(node1, node2);

        customParams.mShadowFadingSigmaDb = 0.0;
        model.SetParams(customParams);
        rssiNoFade = model.ComputeRssi(node1, node2);
        VerifyOrQuit(rssiNoFade == ClipRssiToInt8(ComputeIndoorRssi3gpp(100.0, 0.0, customParams)));
        VerifyOrQuit(rssiWithFade != rssiNoFade);
    }

    {
        FadingModel         edgeFading(kSeed1);
        Position            extremePos{1.0e200, -1.0e200, std::numeric_limits<double>::max()};
        Position            nanPos{std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                        -std::numeric_limits<double>::infinity()};
        FadingModel::Params extremeParams{0.10, 8.03, 4.0, 1.0e15};
        double              f1;
        double              f2;

        edgeFading.AdvanceTime(NumericLimits<uint64_t>::kMax - 10ULL);
        f1 = edgeFading.ComputeFadingDb(extremePos, posA, extremeParams);
        f2 = edgeFading.ComputeFadingDb(posA, extremePos, extremeParams);
        VerifyOrQuit(std::isfinite(f1) && (f1 == f2));

        f1 = edgeFading.ComputeFadingDb(nanPos, posA, extremeParams);
        f2 = edgeFading.ComputeFadingDb(posA, nanPos, extremeParams);
        VerifyOrQuit(std::isfinite(f1) && (f1 == f2));

        extremeParams.mMeanTimeFadingChange = std::numeric_limits<double>::infinity();
        f1                                  = edgeFading.ComputeFadingDb(posA, posB, extremeParams);
        VerifyOrQuit(std::isfinite(f1));

        extremeParams.mShadowFadingSigmaDb  = std::numeric_limits<double>::max();
        extremeParams.mTimeFadingSigmaMaxDb = std::numeric_limits<double>::max();
        edgeFading.ClearCache();
        f1 = edgeFading.ComputeFadingDb(posA, posB, extremeParams);
        VerifyOrQuit(std::isfinite(f1));
    }
}

static void TestBerModel(void)
{
    static constexpr size_t kPsduSmall  = 10;
    static constexpr size_t kPsduMedium = 50;
    static constexpr size_t kPsduLarge  = 127;

    Prng     rngA(42);
    Prng     rngB(42);
    uint64_t savedWord;
    double   prevPsr = 0.0;
    double   psrSmall;
    double   psrMedium;
    double   psrLarge;

    printf("---------------------------------------------------------------------------------------\n");
    printf("TestBerModel\n");

    VerifyOrQuit(BerModel::ComputePacketSuccessRate(6.0, kPsduMedium) == 1.0);
    VerifyOrQuit(BerModel::ComputePacketSuccessRate(20.0, kPsduMedium) == 1.0);
    VerifyOrQuit(BerModel::ComputePacketSuccessRate(std::numeric_limits<double>::infinity(), kPsduMedium) == 1.0);

    VerifyOrQuit(BerModel::ComputePacketSuccessRate(-10.1, kPsduMedium) == 0.0);
    VerifyOrQuit(BerModel::ComputePacketSuccessRate(-25.0, kPsduMedium) == 0.0);
    VerifyOrQuit(BerModel::ComputePacketSuccessRate(-std::numeric_limits<double>::infinity(), kPsduMedium) == 0.0);
    VerifyOrQuit(BerModel::ComputePacketSuccessRate(std::numeric_limits<double>::quiet_NaN(), kPsduMedium) == 0.0);

    for (int sir = -10; sir <= 6; sir++)
    {
        double psr = BerModel::ComputePacketSuccessRate(static_cast<double>(sir), kPsduMedium);

        VerifyOrQuit((psr >= 0.0) && (psr <= 1.0));
        VerifyOrQuit(psr >= prevPsr);
        prevPsr = psr;
    }

    VerifyOrQuit(BerModel::ComputePacketSuccessRate(2.0, kPsduMedium) >
                 BerModel::ComputePacketSuccessRate(-2.0, kPsduMedium));

    psrSmall  = BerModel::ComputePacketSuccessRate(-2.0, kPsduSmall);
    psrMedium = BerModel::ComputePacketSuccessRate(-2.0, kPsduMedium);
    psrLarge  = BerModel::ComputePacketSuccessRate(-2.0, kPsduLarge);
    VerifyOrQuit((psrSmall > psrMedium) && (psrMedium > psrLarge));

    savedWord = rngB.NextU64();
    VerifyOrQuit(BerModel::EvaluateFrameSuccess(6.0, kPsduMedium, rngA));
    VerifyOrQuit(!BerModel::EvaluateFrameSuccess(-12.0, kPsduMedium, rngA));
    VerifyOrQuit(!BerModel::EvaluateFrameSuccess(std::numeric_limits<double>::quiet_NaN(), kPsduMedium, rngA));
    VerifyOrQuit(rngA.NextU64() == savedWord);

    {
        static constexpr uint32_t kTrials = 2000;

        Prng     trialRng1(777);
        Prng     trialRng2(777);
        uint32_t passCount = 0;
        double   expected  = BerModel::ComputePacketSuccessRate(-1.0, kPsduMedium);

        for (uint32_t i = 0; i < kTrials; i++)
        {
            bool ok1 = BerModel::EvaluateFrameSuccess(-1.0, kPsduMedium, trialRng1);
            bool ok2 = BerModel::EvaluateFrameSuccess(-1.0, kPsduMedium, trialRng2);

            VerifyOrQuit(ok1 == ok2);

            if (ok1)
            {
                passCount++;
            }
        }

        VerifyOrQuit(ApproxEqual(static_cast<double>(passCount) / static_cast<double>(kTrials), expected, 0.05));
    }
}

static void TestMediumInterferenceAndEnergyScan(void)
{
    static constexpr uint8_t kChannel11 = 11;
    static constexpr uint8_t kChannel15 = 15;
    static constexpr size_t  kPsduLen   = 60;

    Core               nexus;
    Node              &txNode    = nexus.CreateNode();
    Node              &rxNode    = nexus.CreateNode();
    Node              &intfNode1 = nexus.CreateNode();
    Node              &intfNode2 = nexus.CreateNode();
    RadioModel        &model     = nexus.GetRadioModel();
    RadioModel::Params params;
    double             sampled;
    double             rssi1;
    double             rssi2;
    int16_t            outRssi = 0;

    Log("---------------------------------------------------------------------------------------");
    Log("TestMediumInterferenceAndEnergyScan");

    VerifyOrQuit(ApproxEqual(AddSignalPowersDbm(-80.0, -80.0), -80.0 + (10.0 * std::log10(2.0)), 1e-5));
    VerifyOrQuit(AddSignalPowersDbm(-60.0, -95.0) == -60.0);
    VerifyOrQuit(AddSignalPowersDbm(-95.0, -60.0) == -60.0);
    VerifyOrQuit(AddSignalPowersDbm(-std::numeric_limits<double>::infinity(), -90.0) == -90.0);
    VerifyOrQuit(AddSignalPowersDbm(-90.0, -std::numeric_limits<double>::infinity()) == -90.0);
    VerifyOrQuit(AddSignalPowersDbm(std::numeric_limits<double>::quiet_NaN(), -90.0) == -90.0);
    VerifyOrQuit(AddSignalPowersDbm(std::numeric_limits<double>::quiet_NaN(),
                                    std::numeric_limits<double>::quiet_NaN()) == RadioModel::kRssiMinusInfinityDbm);
    VerifyOrQuit(ApproxEqual(AddSignalPowersDbm(-5000.0, -5000.0), -5000.0 + (10.0 * std::log10(2.0)), 1e-5));

    txNode.SetPosition(0.0f, 0.0f, 0.0f);
    rxNode.SetPosition(50.0f, 0.0f, 0.0f);
    intfNode1.SetPosition(60.0f, 0.0f, 0.0f);
    intfNode2.SetPosition(40.0f, 0.0f, 0.0f);

    VerifyOrQuit(model.SampleChannelRssi(rxNode, kChannel11, nexus) == RadioModel::kRssiMinusInfinityDbm);
    model.BeginTx(txNode.GetId(), kChannel11, 0);
    VerifyOrQuit(model.BeginEnergyScan(rxNode.GetId(), kChannel11, -95.0));
    VerifyOrQuit(model.EndEnergyScan(rxNode.GetId(), kChannel11) == ClipRssiToInt8(RadioModel::kRssiMinusInfinityDbm));

    params                       = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);
    params.mShadowFadingSigmaDb  = 0.0;
    params.mTimeFadingSigmaMaxDb = 0.0;
    model.SetParams(params);

    VerifyOrQuit(model.BeginEnergyScan(txNode.GetId(), kChannel11, params.mNoiseFloorDbm));
    VerifyOrQuit(model.EndEnergyScan(txNode.GetId(), kChannel11) == ClipRssiToInt8(params.mNoiseFloorDbm));

    VerifyOrQuit(ApproxEqual(model.SampleChannelRssi(rxNode, kChannel11, nexus), params.mNoiseFloorDbm));

    model.BeginTx(txNode.GetId(), kChannel11, 0);
    sampled = model.SampleChannelRssi(rxNode, kChannel11, nexus);
    rssi1   = ComputeIndoorRssi3gpp(50.0, 0.0, params);
    VerifyOrQuit(ApproxEqual(sampled, AddSignalPowersDbm(rssi1, params.mNoiseFloorDbm), 1e-4));
    VerifyOrQuit(ApproxEqual(model.SampleChannelRssi(txNode, kChannel11, nexus), params.mNoiseFloorDbm));
    VerifyOrQuit(ApproxEqual(model.SampleChannelRssi(rxNode, kChannel15, nexus), params.mNoiseFloorDbm));

    VerifyOrQuit(model.EvaluateRxSuccess(txNode, rxNode, kChannel11, kPsduLen, outRssi, nexus));
    VerifyOrQuit(outRssi == ClipRssiToInt8(rssi1));

    model.BeginTx(intfNode1.GetId(), kChannel11, 0);
    rssi2   = ComputeIndoorRssi3gpp(10.0, 0.0, params);
    sampled = model.SampleChannelRssi(rxNode, kChannel11, nexus);
    VerifyOrQuit(
        ApproxEqual(sampled, AddSignalPowersDbm(rssi2, AddSignalPowersDbm(rssi1, params.mNoiseFloorDbm)), 1e-4));

    VerifyOrQuit(!model.EvaluateRxSuccess(txNode, rxNode, kChannel11, kPsduLen, outRssi, nexus));
    VerifyOrQuit(outRssi == ClipRssiToInt8(rssi1));

    model.EndTx(intfNode1.GetId(), kChannel11);
    VerifyOrQuit(!model.EvaluateRxSuccess(txNode, rxNode, kChannel11, kPsduLen, outRssi, nexus));

    model.EndTx(txNode.GetId(), kChannel11);
    VerifyOrQuit(ApproxEqual(model.SampleChannelRssi(rxNode, kChannel11, nexus), params.mNoiseFloorDbm));

    model.BeginTx(txNode.GetId(), kChannel11, 0);
    model.BeginTx(intfNode1.GetId(), kChannel15, 10);
    VerifyOrQuit(model.EvaluateRxSuccess(txNode, rxNode, kChannel11, kPsduLen, outRssi, nexus));
    model.EndTx(intfNode1.GetId(), kChannel15);

    model.BeginTx(rxNode.GetId(), kChannel11, 0);
    VerifyOrQuit(!model.EvaluateRxSuccess(txNode, rxNode, kChannel11, kPsduLen, outRssi, nexus));
    model.EndTx(rxNode.GetId(), kChannel11);

    model.BeginTx(rxNode.GetId(), kChannel15, 0);
    VerifyOrQuit(!model.EvaluateRxSuccess(txNode, rxNode, kChannel11, kPsduLen, outRssi, nexus));
    model.EndTx(rxNode.GetId(), kChannel15);

    model.EndTx(txNode.GetId(), kChannel11);

    VerifyOrQuit(model.EndEnergyScan(rxNode.GetId(), kChannel11) == OT_RADIO_RSSI_INVALID);

    {
        double initialRssi = model.SampleChannelRssi(rxNode, kChannel11, nexus);
        int8_t peakRssi;
        double expectedPeak;

        VerifyOrQuit(model.BeginEnergyScan(rxNode.GetId(), kChannel11, initialRssi));
        VerifyOrQuit(!model.BeginEnergyScan(rxNode.GetId(), kChannel11, initialRssi));

        model.BeginTx(txNode.GetId(), kChannel11, 0);
        model.UpdateEnergyScans(kChannel11, nexus);
        VerifyOrQuit(!model.BeginEnergyScan(txNode.GetId(), kChannel11, initialRssi));

        model.BeginTx(intfNode2.GetId(), kChannel11, 6);
        model.UpdateEnergyScans(kChannel11, nexus);

        expectedPeak = AddSignalPowersDbm(ComputeIndoorRssi3gpp(10.0, 6.0, params),
                                          AddSignalPowersDbm(rssi1, params.mNoiseFloorDbm));

        model.EndTx(intfNode2.GetId(), kChannel11);
        model.EndTx(txNode.GetId(), kChannel11);

        peakRssi = model.EndEnergyScan(rxNode.GetId(), kChannel11);
        VerifyOrQuit(peakRssi == ClipRssiToInt8(expectedPeak));
        VerifyOrQuit(model.EndEnergyScan(rxNode.GetId(), kChannel11) == OT_RADIO_RSSI_INVALID);
    }
}

static void TestPlatRadioGetRssi(void)
{
    static constexpr uint8_t kChannel11 = 11;
    static constexpr uint8_t kChannel15 = 15;

    Core               nexus;
    Node              &rxNode    = nexus.CreateNode();
    Node              &txNode    = nexus.CreateNode();
    Node              &otherNode = nexus.CreateNode();
    RadioModel        &model     = nexus.GetRadioModel();
    RadioModel::Params params;
    double             expectedSignal;
    int8_t             expectedRssi;
    int8_t             noiseFloorRssi;

    Log("---------------------------------------------------------------------------------------");
    Log("TestPlatRadioGetRssi");

    VerifyOrQuit((otPlatRadioGetCaps(&rxNode.GetInstance()) & OT_RADIO_CAPS_ENERGY_SCAN) != 0);

    rxNode.SetPosition(0.0f, 0.0f, 0.0f);
    txNode.SetPosition(50.0f, 0.0f, 0.0f);
    otherNode.SetPosition(20.0f, 0.0f, 0.0f);

    SuccessOrQuit(otPlatRadioDisable(&rxNode.GetInstance()));
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == OT_RADIO_RSSI_INVALID);

    SuccessOrQuit(otPlatRadioEnable(&rxNode.GetInstance()));
    VerifyOrQuit(otPlatRadioGetState(&rxNode.GetInstance()) == OT_RADIO_STATE_SLEEP);
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == OT_RADIO_RSSI_INVALID);

    SuccessOrQuit(otPlatRadioReceive(&rxNode.GetInstance(), 0));
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == OT_RADIO_RSSI_INVALID);

    SuccessOrQuit(otPlatRadioReceive(&rxNode.GetInstance(), ot::Radio::kChannelMin - 1));
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == OT_RADIO_RSSI_INVALID);

    SuccessOrQuit(otPlatRadioReceive(&rxNode.GetInstance(), ot::Radio::kChannelMax + 1));
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == OT_RADIO_RSSI_INVALID);

    SuccessOrQuit(otPlatRadioReceive(&rxNode.GetInstance(), kChannel11));
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == Radio::kRadioSensitivity);

    model.SetPreset(RadioModel::kIdeal);
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == Radio::kRadioSensitivity);

    params                       = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);
    params.mShadowFadingSigmaDb  = 0.0;
    params.mTimeFadingSigmaMaxDb = 0.0;
    model.SetParams(params);
    noiseFloorRssi = ClipRssiToInt8(params.mNoiseFloorDbm);

    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == noiseFloorRssi);

    model.BeginTx(txNode.GetId(), kChannel11, 0);
    expectedSignal = ComputeIndoorRssi3gpp(50.0, 0.0, params);
    expectedRssi   = ClipRssiToInt8(AddSignalPowersDbm(expectedSignal, params.mNoiseFloorDbm));
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == expectedRssi);
    VerifyOrQuit(expectedRssi > noiseFloorRssi);
    model.EndTx(txNode.GetId(), kChannel11);
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == noiseFloorRssi);

    model.BeginTx(otherNode.GetId(), kChannel15, 4);
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == noiseFloorRssi);

    SuccessOrQuit(otPlatRadioReceive(&rxNode.GetInstance(), kChannel15));
    expectedSignal = ComputeIndoorRssi3gpp(20.0, 4.0, params);
    expectedRssi   = ClipRssiToInt8(AddSignalPowersDbm(expectedSignal, params.mNoiseFloorDbm));
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == expectedRssi);
    model.EndTx(otherNode.GetId(), kChannel15);

    SuccessOrQuit(otPlatRadioReceive(&rxNode.GetInstance(), kChannel11));
    model.BeginTx(rxNode.GetId(), kChannel11, 0);
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == noiseFloorRssi);
    model.EndTx(rxNode.GetId(), kChannel11);

    SuccessOrQuit(otPlatRadioTransmit(&rxNode.GetInstance(), otPlatRadioGetTransmitBuffer(&rxNode.GetInstance())));
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == OT_RADIO_RSSI_INVALID);

    SuccessOrQuit(nexus.SetNodePowered(rxNode.GetId(), false));
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == OT_RADIO_RSSI_INVALID);
}

static void TestPlatRadioEnergyScanPlatform(void)
{
    static constexpr uint8_t  kChannel11    = 11;
    static constexpr uint8_t  kChannel15    = 15;
    static constexpr uint16_t kScanDuration = 20;

    Core               nexus;
    Node              &rxNode = nexus.CreateNode();
    RadioModel        &model  = nexus.GetRadioModel();
    RadioModel::Params params;
    uint64_t           nextEventUs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestPlatRadioEnergyScanPlatform");

    params                       = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);
    params.mShadowFadingSigmaDb  = 0.0;
    params.mTimeFadingSigmaMaxDb = 0.0;
    model.SetParams(params);

    rxNode.Get<Mac::Mac>().SetEnabled(false);

    SuccessOrQuit(otPlatRadioDisable(&rxNode.GetInstance()));
    VerifyOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), kChannel11, kScanDuration) == kErrorInvalidState);

    SuccessOrQuit(otPlatRadioEnable(&rxNode.GetInstance()));
    VerifyOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), 0, kScanDuration) == kErrorInvalidArgs);
    VerifyOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), ot::Radio::kChannelMin - 1, kScanDuration) ==
                 kErrorInvalidArgs);
    VerifyOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), ot::Radio::kChannelMax + 1, kScanDuration) ==
                 kErrorInvalidArgs);
    VerifyOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), 255, kScanDuration) == kErrorInvalidArgs);
    VerifyOrQuit(!rxNode.mRadio.mEnergyScanning);
    VerifyOrQuit(rxNode.mRadio.mEnergyScanEventId == Scheduler::kInvalidEventId);

    SuccessOrQuit(otPlatRadioReceive(&rxNode.GetInstance(), kChannel11));
    SuccessOrQuit(otPlatRadioTransmit(&rxNode.GetInstance(), otPlatRadioGetTransmitBuffer(&rxNode.GetInstance())));
    VerifyOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), kChannel11, kScanDuration) == kErrorInvalidState);
    VerifyOrQuit(!rxNode.mRadio.mEnergyScanning);
    rxNode.mRadio.mState = Radio::kStateReceive;
    nexus.ClearPendingAction(rxNode);

    model.BeginTx(rxNode.GetId(), kChannel11, 0);
    VerifyOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), kChannel11, kScanDuration) == kErrorBusy);
    VerifyOrQuit(!rxNode.mRadio.mEnergyScanning);
    model.EndTx(rxNode.GetId(), kChannel11);

    SuccessOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), kChannel11, kScanDuration));
    VerifyOrQuit(rxNode.mRadio.mEnergyScanning);
    VerifyOrQuit(rxNode.mRadio.mEnergyScanEventId != Scheduler::kInvalidEventId);
    VerifyOrQuit(rxNode.mRadio.mState == Radio::kStateReceive);
    VerifyOrQuit(rxNode.mRadio.mChannel == kChannel11);

    VerifyOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), kChannel15, kScanDuration) == kErrorBusy);
    VerifyOrQuit(otPlatRadioReceive(&rxNode.GetInstance(), kChannel15) == kErrorInvalidState);
    VerifyOrQuit(otPlatRadioTransmit(&rxNode.GetInstance(), otPlatRadioGetTransmitBuffer(&rxNode.GetInstance())) ==
                 kErrorInvalidState);
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == OT_RADIO_RSSI_INVALID);
    VerifyOrQuit(rxNode.mRadio.mChannel == kChannel11);

    nexus.AdvanceTime(kScanDuration - 1);
    VerifyOrQuit(rxNode.mRadio.mEnergyScanning);

    nexus.AdvanceTime(1);
    VerifyOrQuit(!rxNode.mRadio.mEnergyScanning);
    VerifyOrQuit(rxNode.mRadio.mEnergyScanEventId == Scheduler::kInvalidEventId);
    VerifyOrQuit(rxNode.mRadio.mState == Radio::kStateReceive);
    VerifyOrQuit(rxNode.mRadio.mChannel == kChannel11);
    VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == ClipRssiToInt8(params.mNoiseFloorDbm));
    VerifyOrQuit(model.EndEnergyScan(rxNode.GetId(), kChannel11) == OT_RADIO_RSSI_INVALID);

    SuccessOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), kChannel15, 0));
    VerifyOrQuit(rxNode.mRadio.mEnergyScanning);
    VerifyOrQuit(rxNode.mRadio.mEnergyScanEventId != Scheduler::kInvalidEventId);
    nexus.AdvanceTime(0);
    VerifyOrQuit(!rxNode.mRadio.mEnergyScanning);
    VerifyOrQuit(rxNode.mRadio.mEnergyScanEventId == Scheduler::kInvalidEventId);
    VerifyOrQuit(rxNode.mRadio.mState == Radio::kStateReceive);
    VerifyOrQuit(rxNode.mRadio.mChannel == kChannel15);
    VerifyOrQuit(model.EndEnergyScan(rxNode.GetId(), kChannel15) == OT_RADIO_RSSI_INVALID);

    SuccessOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), kChannel11, kScanDuration));
    SuccessOrQuit(otPlatRadioDisable(&rxNode.GetInstance()));
    VerifyOrQuit(!rxNode.mRadio.mEnergyScanning);
    VerifyOrQuit(rxNode.mRadio.mEnergyScanEventId == Scheduler::kInvalidEventId);
    VerifyOrQuit(model.EndEnergyScan(rxNode.GetId(), kChannel11) == OT_RADIO_RSSI_INVALID);
    nexus.AdvanceTime(kScanDuration + 5);

    SuccessOrQuit(otPlatRadioEnable(&rxNode.GetInstance()));
    SuccessOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), kChannel11, kScanDuration));
    SuccessOrQuit(otPlatRadioSleep(&rxNode.GetInstance()));
    VerifyOrQuit(rxNode.mRadio.mState == Radio::kStateSleep);
    VerifyOrQuit(!rxNode.mRadio.mEnergyScanning);
    VerifyOrQuit(rxNode.mRadio.mEnergyScanEventId == Scheduler::kInvalidEventId);
    VerifyOrQuit(model.EndEnergyScan(rxNode.GetId(), kChannel11) == OT_RADIO_RSSI_INVALID);
    nexus.AdvanceTime(kScanDuration + 5);

    SuccessOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), kChannel11, kScanDuration));
    SuccessOrQuit(nexus.SetNodePowered(rxNode.GetId(), false));
    VerifyOrQuit(!rxNode.mRadio.mEnergyScanning);
    VerifyOrQuit(rxNode.mRadio.mEnergyScanEventId == Scheduler::kInvalidEventId);
    VerifyOrQuit(model.EndEnergyScan(rxNode.GetId(), kChannel11) == OT_RADIO_RSSI_INVALID);
    VerifyOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), kChannel11, kScanDuration) == kErrorInvalidState);
    nexus.AdvanceTime(kScanDuration + 5);

    SuccessOrQuit(nexus.SetNodePowered(rxNode.GetId(), true));
    rxNode.Get<Mac::Mac>().SetEnabled(false);
    SuccessOrQuit(otPlatRadioEnable(&rxNode.GetInstance()));
    SuccessOrQuit(otPlatRadioEnergyScan(&rxNode.GetInstance(), kChannel11, kScanDuration));
    {
        uint32_t removedId = rxNode.GetId();

        SuccessOrQuit(nexus.RemoveNode(removedId));
        VerifyOrQuit(model.EndEnergyScan(removedId, kChannel11) == OT_RADIO_RSSI_INVALID);
        nexus.AdvanceTime(kScanDuration + 5);
    }

    {
        Node    &resetNode   = nexus.CreateNode();
        uint32_t resetNodeId = resetNode.GetId();

        resetNode.Get<Mac::Mac>().SetEnabled(false);
        SuccessOrQuit(otPlatRadioEnable(&resetNode.GetInstance()));
        SuccessOrQuit(otPlatRadioEnergyScan(&resetNode.GetInstance(), kChannel11, kScanDuration));
        nexus.Reset();
        VerifyOrQuit(!nexus.GetScheduler().GetNextEventTimeUs(nextEventUs));
        VerifyOrQuit(model.EndEnergyScan(resetNodeId, kChannel11) == OT_RADIO_RSSI_INVALID);
        nexus.AdvanceTime(kScanDuration + 5);
    }
}

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
struct EnergyScanContext
{
    static constexpr uint16_t kMaxResults = 16;

    void Clear(void)
    {
        mDone          = false;
        mCallbackCount = 0;
        mDoneTimeUs    = 0;
        mResults.Clear();
    }

    bool                                   mDone;
    uint32_t                               mCallbackCount;
    uint64_t                               mDoneTimeUs;
    Array<otEnergyScanResult, kMaxResults> mResults;
};

static void HandleLinkEnergyScanResult(otEnergyScanResult *aResult, void *aContext)
{
    EnergyScanContext &context = *static_cast<EnergyScanContext *>(aContext);

    context.mCallbackCount++;

    if (aResult == nullptr)
    {
        context.mDone       = true;
        context.mDoneTimeUs = Core::Get().GetNowMicro64();
    }
    else
    {
        VerifyOrQuit(!context.mDone);
        SuccessOrQuit(context.mResults.PushBack(*aResult));
    }
}

struct ScheduledTxWindow
{
    uint32_t mNodeId;
    uint8_t  mChannel;
    int8_t   mTxPowerDbm;
};

static void HandleBeginScheduledTxWindow(void *aContext)
{
    const ScheduledTxWindow &tx    = *static_cast<const ScheduledTxWindow *>(aContext);
    Core                    &core  = Core::Get();
    RadioModel              &model = core.GetRadioModel();

    model.BeginTx(tx.mNodeId, tx.mChannel, tx.mTxPowerDbm);
    model.UpdateEnergyScans(tx.mChannel, core);
}

static void HandleEndScheduledTxWindow(void *aContext)
{
    const ScheduledTxWindow &tx = *static_cast<const ScheduledTxWindow *>(aContext);

    Core::Get().GetRadioModel().EndTx(tx.mNodeId, tx.mChannel);
}

static void TestLinkEnergyScanEndToEnd(void)
{
    static constexpr uint8_t  kChannel11     = 11;
    static constexpr uint8_t  kChannel12     = 12;
    static constexpr uint8_t  kChannel15     = 15;
    static constexpr uint32_t kMultiChMask   = (1UL << kChannel11) | (1UL << kChannel12) | (1UL << kChannel15);
    static constexpr uint16_t kScanDuration  = 50;
    static constexpr uint16_t kQuietDuration = 40;

    Log("---------------------------------------------------------------------------------------");
    Log("TestLinkEnergyScanEndToEnd");

    {
        Core              nexus;
        Node             &scanner = nexus.CreateNode();
        EnergyScanContext scanCtx;
        uint64_t          startUs;

        nexus.AdvanceTime(0);
        scanner.Get<Mac::Mac>().SetEnabled(true);
        scanner.Get<Mac::Mac>().SetRxOnWhenIdle(true);
        IgnoreError(scanner.Get<Utils::ChannelMonitor>().Stop());
        SuccessOrQuit(scanner.Get<Mac::Mac>().SetPanChannel(kChannel11));

        scanCtx.Clear();
        startUs = nexus.GetNowMicro64();
        SuccessOrQuit(otLinkEnergyScan(&scanner.GetInstance(), kMultiChMask, kScanDuration, HandleLinkEnergyScanResult,
                                       &scanCtx));
        VerifyOrQuit(otLinkIsEnergyScanInProgress(&scanner.GetInstance()));
        VerifyOrQuit(!scanCtx.mDone);
        VerifyOrQuit(scanCtx.mCallbackCount == 0);

        nexus.AdvanceTime((3 * kScanDuration) - 1);
        VerifyOrQuit(otLinkIsEnergyScanInProgress(&scanner.GetInstance()));
        VerifyOrQuit(!scanCtx.mDone);

        nexus.AdvanceTime(1);
        VerifyOrQuit(!otLinkIsEnergyScanInProgress(&scanner.GetInstance()));
        VerifyOrQuit(scanCtx.mDone);
        VerifyOrQuit(scanCtx.mDoneTimeUs == startUs + (3ULL * kScanDuration * 1000ULL));
        VerifyOrQuit(scanCtx.mResults.GetLength() == 3);
        VerifyOrQuit((scanCtx.mResults[0].mChannel == kChannel11) &&
                     (scanCtx.mResults[0].mMaxRssi == Radio::kRadioSensitivity));
        VerifyOrQuit((scanCtx.mResults[1].mChannel == kChannel12) &&
                     (scanCtx.mResults[1].mMaxRssi == Radio::kRadioSensitivity));
        VerifyOrQuit((scanCtx.mResults[2].mChannel == kChannel15) &&
                     (scanCtx.mResults[2].mMaxRssi == Radio::kRadioSensitivity));

        scanCtx.Clear();
        SuccessOrQuit(otLinkEnergyScan(&scanner.GetInstance(), kMultiChMask, 0, HandleLinkEnergyScanResult, &scanCtx));
        nexus.AdvanceTime(1);
        VerifyOrQuit(scanCtx.mDone);
        VerifyOrQuit(scanCtx.mResults.GetLength() == 3);
        for (const otEnergyScanResult &result : scanCtx.mResults)
        {
            VerifyOrQuit(result.mMaxRssi == Radio::kRadioSensitivity);
        }

        {
            Node &subMacNode = nexus.CreateNode();

            subMacNode.Get<Mac::Mac>().SetEnabled(true);
            subMacNode.Get<Mac::Mac>().SetRxOnWhenIdle(true);
            IgnoreError(subMacNode.Get<Utils::ChannelMonitor>().Stop());

            SuccessOrQuit(subMacNode.Get<Mac::SubMac>().EnergyScan(kChannel11, 0));
            VerifyOrQuit(subMacNode.mRadio.mEnergyScanning);
            VerifyOrQuit(subMacNode.Get<Mac::SubMac>().IsTransmittingOrScanning());
            nexus.AdvanceTime(0);
            VerifyOrQuit(!subMacNode.mRadio.mEnergyScanning);
            VerifyOrQuit(!subMacNode.Get<Mac::SubMac>().IsTransmittingOrScanning());

            scanCtx.Clear();
            SuccessOrQuit(otLinkEnergyScan(&subMacNode.GetInstance(), 1UL << kChannel11, 10, HandleLinkEnergyScanResult,
                                           &scanCtx));
            nexus.AdvanceTime(10);
            VerifyOrQuit(scanCtx.mDone);
            VerifyOrQuit(scanCtx.mResults.GetLength() == 1);
            VerifyOrQuit((scanCtx.mResults[0].mChannel == kChannel11) &&
                         (scanCtx.mResults[0].mMaxRssi == Radio::kRadioSensitivity));
        }
    }

    {
        Core               nexus;
        Node              &scanner     = nexus.CreateNode();
        Node              &txNode      = nexus.CreateNode();
        Node              &otherChNode = nexus.CreateNode();
        RadioModel        &model       = nexus.GetRadioModel();
        RadioModel::Params params;
        EnergyScanContext  scanCtx;
        ScheduledTxWindow  coChannelTx;
        ScheduledTxWindow  otherChannelTx;
        int8_t             noiseFloorRssi;
        int8_t             expectedCh12Rssi;
        uint64_t           startUs;

        scanner.SetPosition(0.0f, 0.0f, 0.0f);
        txNode.SetPosition(50.0f, 0.0f, 0.0f);
        otherChNode.SetPosition(10.0f, 0.0f, 0.0f);

        params                       = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);
        params.mShadowFadingSigmaDb  = 0.0;
        params.mTimeFadingSigmaMaxDb = 0.0;
        model.SetParams(params);
        noiseFloorRssi = ClipRssiToInt8(params.mNoiseFloorDbm);

        nexus.AdvanceTime(0);
        scanner.Get<Mac::Mac>().SetEnabled(true);
        scanner.Get<Mac::Mac>().SetRxOnWhenIdle(true);
        IgnoreError(scanner.Get<Utils::ChannelMonitor>().Stop());
        SuccessOrQuit(scanner.Get<Mac::Mac>().SetPanChannel(kChannel11));

        scanCtx.Clear();
        startUs = nexus.GetNowMicro64();
        SuccessOrQuit(otLinkEnergyScan(&scanner.GetInstance(), 1UL << kChannel11, kQuietDuration,
                                       HandleLinkEnergyScanResult, &scanCtx));
        VerifyOrQuit(otLinkIsEnergyScanInProgress(&scanner.GetInstance()));
        VerifyOrQuit(scanCtx.mCallbackCount == 0);

        nexus.AdvanceTime(kQuietDuration - 1);
        VerifyOrQuit(!scanCtx.mDone);

        nexus.AdvanceTime(1);
        VerifyOrQuit(scanCtx.mDone);
        VerifyOrQuit(scanCtx.mDoneTimeUs == startUs + (static_cast<uint64_t>(kQuietDuration) * 1000ULL));
        VerifyOrQuit(scanCtx.mResults.GetLength() == 1);
        VerifyOrQuit((scanCtx.mResults[0].mChannel == kChannel11) && (scanCtx.mResults[0].mMaxRssi == noiseFloorRssi));

        scanCtx.Clear();
        startUs        = nexus.GetNowMicro64();
        coChannelTx    = ScheduledTxWindow{txNode.GetId(), kChannel12, 0};
        otherChannelTx = ScheduledTxWindow{otherChNode.GetId(), kChannel15, 6};

        SuccessOrQuit(otLinkEnergyScan(&scanner.GetInstance(), kMultiChMask, kScanDuration, HandleLinkEnergyScanResult,
                                       &scanCtx));
        nexus.GetScheduler().ScheduleAt(startUs + (60ULL * 1000ULL), HandleBeginScheduledTxWindow, &coChannelTx);
        nexus.GetScheduler().ScheduleAt(startUs + (60ULL * 1000ULL), HandleBeginScheduledTxWindow, &otherChannelTx);
        nexus.GetScheduler().ScheduleAt(startUs + (80ULL * 1000ULL), HandleEndScheduledTxWindow, &coChannelTx);
        nexus.GetScheduler().ScheduleAt(startUs + (80ULL * 1000ULL), HandleEndScheduledTxWindow, &otherChannelTx);

        nexus.AdvanceTime((3 * kScanDuration) - 1);
        VerifyOrQuit(otLinkIsEnergyScanInProgress(&scanner.GetInstance()));
        VerifyOrQuit(!scanCtx.mDone);

        nexus.AdvanceTime(1);
        VerifyOrQuit(!otLinkIsEnergyScanInProgress(&scanner.GetInstance()));
        VerifyOrQuit(scanCtx.mDone);
        VerifyOrQuit(scanCtx.mDoneTimeUs == startUs + (3ULL * kScanDuration * 1000ULL));
        VerifyOrQuit(scanCtx.mResults.GetLength() == 3);

        expectedCh12Rssi =
            ClipRssiToInt8(AddSignalPowersDbm(ComputeIndoorRssi3gpp(50.0, 0.0, params), params.mNoiseFloorDbm));
        VerifyOrQuit(expectedCh12Rssi > noiseFloorRssi);
        VerifyOrQuit((scanCtx.mResults[0].mChannel == kChannel11) && (scanCtx.mResults[0].mMaxRssi == noiseFloorRssi));
        VerifyOrQuit((scanCtx.mResults[1].mChannel == kChannel12) &&
                     (scanCtx.mResults[1].mMaxRssi == expectedCh12Rssi));
        VerifyOrQuit((scanCtx.mResults[2].mChannel == kChannel15) && (scanCtx.mResults[2].mMaxRssi == noiseFloorRssi));
        VerifyOrQuit(scanner.mRadio.mChannel == kChannel11);

        model.BeginTx(txNode.GetId(), kChannel12, 0);
        scanCtx.Clear();
        SuccessOrQuit(otLinkEnergyScan(&scanner.GetInstance(), (1UL << kChannel11) | (1UL << kChannel12), 0,
                                       HandleLinkEnergyScanResult, &scanCtx));
        nexus.AdvanceTime(1);
        VerifyOrQuit(scanCtx.mDone);
        VerifyOrQuit(scanCtx.mResults.GetLength() == 2);
        VerifyOrQuit((scanCtx.mResults[0].mChannel == kChannel11) && (scanCtx.mResults[0].mMaxRssi == noiseFloorRssi));
        VerifyOrQuit((scanCtx.mResults[1].mChannel == kChannel12) &&
                     (scanCtx.mResults[1].mMaxRssi == expectedCh12Rssi));

        scanCtx.Clear();
        startUs     = nexus.GetNowMicro64();
        coChannelTx = ScheduledTxWindow{txNode.GetId(), kChannel12, 0};
        SuccessOrQuit(otLinkEnergyScan(&scanner.GetInstance(), 1UL << kChannel12, kScanDuration,
                                       HandleLinkEnergyScanResult, &scanCtx));
        nexus.GetScheduler().ScheduleAt(startUs + (10ULL * 1000ULL), HandleEndScheduledTxWindow, &coChannelTx);
        nexus.AdvanceTime(kScanDuration);
        VerifyOrQuit(scanCtx.mDone);
        VerifyOrQuit(scanCtx.mResults.GetLength() == 1);
        VerifyOrQuit((scanCtx.mResults[0].mChannel == kChannel12) &&
                     (scanCtx.mResults[0].mMaxRssi == expectedCh12Rssi));

        model.SetPreset(RadioModel::kInstantDefault);
        scanCtx.Clear();
        SuccessOrQuit(otLinkEnergyScan(&scanner.GetInstance(), 1UL << kChannel11, kScanDuration,
                                       HandleLinkEnergyScanResult, &scanCtx));
        nexus.AdvanceTime(10);
        VerifyOrQuit(scanner.mRadio.mEnergyScanning);
        model.SetParams(params);
        nexus.AdvanceTime(kScanDuration - 10);
        VerifyOrQuit(scanCtx.mDone);
        VerifyOrQuit(scanCtx.mResults.GetLength() == 1);
        VerifyOrQuit((scanCtx.mResults[0].mChannel == kChannel11) && (scanCtx.mResults[0].mMaxRssi == noiseFloorRssi));

        scanCtx.Clear();
        SuccessOrQuit(otLinkEnergyScan(&scanner.GetInstance(), 1UL << kChannel11, kScanDuration,
                                       HandleLinkEnergyScanResult, &scanCtx));
        nexus.AdvanceTime(10);
        VerifyOrQuit(scanner.mRadio.mEnergyScanning);
        model.SetPreset(RadioModel::kInstantDefault);
        nexus.AdvanceTime(kScanDuration - 10);
        VerifyOrQuit(scanCtx.mDone);
        VerifyOrQuit(scanCtx.mResults.GetLength() == 1);
        VerifyOrQuit((scanCtx.mResults[0].mChannel == kChannel11) &&
                     (scanCtx.mResults[0].mMaxRssi == Radio::kRadioSensitivity));
        model.SetParams(params);

        scanCtx.Clear();
        SuccessOrQuit(
            otLinkEnergyScan(&scanner.GetInstance(), 1UL << kChannel11, 100, HandleLinkEnergyScanResult, &scanCtx));
        nexus.AdvanceTime(20);
        VerifyOrQuit(scanner.mRadio.mEnergyScanning);
        VerifyOrQuit(scanCtx.mCallbackCount == 0);
        scanner.Reset();
        VerifyOrQuit(!scanner.mRadio.mEnergyScanning);
        VerifyOrQuit(model.EndEnergyScan(scanner.GetId(), kChannel11) == OT_RADIO_RSSI_INVALID);
        nexus.AdvanceTime(200);
        VerifyOrQuit(scanCtx.mCallbackCount == 0);
        VerifyOrQuit(!scanCtx.mDone);

        scanner.Get<Mac::Mac>().SetEnabled(true);
        scanner.Get<Mac::Mac>().SetRxOnWhenIdle(true);
        IgnoreError(scanner.Get<Utils::ChannelMonitor>().Stop());

        scanCtx.Clear();
        SuccessOrQuit(
            otLinkEnergyScan(&scanner.GetInstance(), 1UL << kChannel11, 100, HandleLinkEnergyScanResult, &scanCtx));
        nexus.AdvanceTime(20);
        VerifyOrQuit(scanner.mRadio.mEnergyScanning);
        VerifyOrQuit(scanCtx.mCallbackCount == 0);
        scanner.Get<Mac::Mac>().SetEnabled(false);
        VerifyOrQuit(!scanner.mRadio.mEnergyScanning);
        VerifyOrQuit(model.EndEnergyScan(scanner.GetId(), kChannel11) == OT_RADIO_RSSI_INVALID);
        nexus.AdvanceTime(200);
        VerifyOrQuit(scanCtx.mCallbackCount == 0);
        VerifyOrQuit(!scanCtx.mDone);

        scanner.Reset();
        scanner.Get<Mac::Mac>().SetEnabled(true);
        scanner.Get<Mac::Mac>().SetRxOnWhenIdle(true);
        IgnoreError(scanner.Get<Utils::ChannelMonitor>().Stop());

        scanCtx.Clear();
        SuccessOrQuit(
            otLinkEnergyScan(&scanner.GetInstance(), 1UL << kChannel11, 100, HandleLinkEnergyScanResult, &scanCtx));
        nexus.AdvanceTime(20);
        VerifyOrQuit(scanner.mRadio.mEnergyScanning);
        SuccessOrQuit(nexus.SetNodePowered(scanner.GetId(), false));
        VerifyOrQuit(!scanner.mRadio.mEnergyScanning);
        VerifyOrQuit(model.EndEnergyScan(scanner.GetId(), kChannel11) == OT_RADIO_RSSI_INVALID);
        nexus.AdvanceTime(200);
        VerifyOrQuit(scanCtx.mCallbackCount == 0);
        VerifyOrQuit(!scanCtx.mDone);

        SuccessOrQuit(nexus.SetNodePowered(scanner.GetId(), true));
        scanner.Get<Mac::Mac>().SetEnabled(true);
        scanner.Get<Mac::Mac>().SetRxOnWhenIdle(true);
        IgnoreError(scanner.Get<Utils::ChannelMonitor>().Stop());

        scanCtx.Clear();
        SuccessOrQuit(
            otLinkEnergyScan(&scanner.GetInstance(), 1UL << kChannel11, 100, HandleLinkEnergyScanResult, &scanCtx));
        nexus.AdvanceTime(20);
        VerifyOrQuit(scanner.mRadio.mEnergyScanning);
        {
            uint32_t removedId = scanner.GetId();

            SuccessOrQuit(nexus.RemoveNode(removedId));
            VerifyOrQuit(model.EndEnergyScan(removedId, kChannel11) == OT_RADIO_RSSI_INVALID);
            nexus.AdvanceTime(200);
            VerifyOrQuit(scanCtx.mCallbackCount == 0);
            VerifyOrQuit(!scanCtx.mDone);
        }
    }
}

static void TestLiveNetworkWithPresets(void)
{
    static constexpr uint32_t kFormNetworkTime = 13 * 1000;
    static constexpr uint32_t kAttachTime      = 20 * 1000;

    Log("---------------------------------------------------------------------------------------");
    Log("TestLiveNetworkWithPresets");

    {
        Core         nexus;
        Node        &leader = nexus.CreateNode();
        Node        &fed    = nexus.CreateNode();
        Ip6::Address leaderMleid;
        Ip6::Address fedMleid;

        nexus.GetRadioModel().SetPreset(RadioModel::kIdeal);

        leader.SetName("LEADER");
        fed.SetName("FED");
        leader.SetPosition(0.0f, 0.0f, 0.0f);
        fed.SetPosition(50.0f, 0.0f, 0.0f);
        leader.SetRadioRange(100.0f);
        fed.SetRadioRange(100.0f);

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

        fed.SetPosition(150.0f, 0.0f, 0.0f);
        nexus.SendAndVerifyNoEchoResponse(fed, leaderMleid);
        nexus.SendAndVerifyNoEchoResponse(leader, fedMleid);

        fed.SetPosition(80.0f, 0.0f, 0.0f);
        nexus.SendAndVerifyEchoRequest(fed, leaderMleid);
        nexus.SendAndVerifyEchoRequest(leader, fedMleid);
    }

    {
        Core         nexus;
        Node        &leader = nexus.CreateNode();
        Node        &fed    = nexus.CreateNode();
        Ip6::Address leaderMleid;
        Ip6::Address fedMleid;

        nexus.SetRandomSeed(42);
        nexus.GetRadioModel().SetPreset(RadioModel::kMidisc);

        leader.SetName("LEADER");
        fed.SetName("FED");
        leader.SetPosition(0.0f, 0.0f, 0.0f);
        fed.SetPosition(30.0f, 0.0f, 0.0f);
        leader.SetRadioRange(100.0f);
        fed.SetRadioRange(100.0f);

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

        fed.SetPosition(150.0f, 0.0f, 0.0f);
        nexus.SendAndVerifyNoEchoResponse(fed, leaderMleid);
        nexus.SendAndVerifyNoEchoResponse(leader, fedMleid);
    }
}
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestPrngDistributions();
    ot::Nexus::TestInstantDefaultEquivalence();
    ot::Nexus::TestPresetsAndPathlossCurves();
    ot::Nexus::TestFadingAndRssiHelpers();
    ot::Nexus::TestBerModel();
    ot::Nexus::TestMediumInterferenceAndEnergyScan();
    ot::Nexus::TestPlatRadioGetRssi();
    ot::Nexus::TestPlatRadioEnergyScanPlatform();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    ot::Nexus::TestLinkEnergyScanEndToEnd();
    ot::Nexus::TestLiveNetworkWithPresets();
#endif
    printf("All tests passed\n");
    return 0;
}
