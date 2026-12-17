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

static void TestRadioEndpoint(void)
{
    static constexpr uint8_t kChannel11 = 11;
    static constexpr size_t  kPsduLen   = 60;

    static const RadioModel::Preset kPresets[] = {
        RadioModel::kInstantDefault,     RadioModel::kIdeal,  RadioModel::kIdealRssi,
        RadioModel::kMutualInterference, RadioModel::kMidisc, RadioModel::kOutdoor,
    };

    Core               nexus;
    Node              &txNode   = nexus.CreateNode();
    Node              &rxNode   = nexus.CreateNode();
    Node              &intfNode = nexus.CreateNode();
    RadioModel        &model    = nexus.GetRadioModel();
    RadioEndpoint      defaultEp;
    RadioEndpoint      txEp;
    RadioEndpoint      rxEp;
    RadioEndpoint      unknownEp;
    RadioModel::Params params;
    int16_t            nodeRssi;
    int16_t            epRssi;
    bool               nodeFcsError;
    bool               epFcsError;
    uint32_t           removedId;

    Log("---------------------------------------------------------------------------------------");
    Log("TestRadioEndpoint");

    VerifyOrQuit(defaultEp.mId == kInvalidNodeId);
    VerifyOrQuit(defaultEp.mX == 0.0f);
    VerifyOrQuit(defaultEp.mY == 0.0f);
    VerifyOrQuit(defaultEp.mZ == 0.0f);
    VerifyOrQuit(defaultEp.mRadioRange == 0.0f);
    VerifyOrQuit(defaultEp.mTxPower == 0);
    VerifyOrQuit(!defaultEp.mPowered);

    txNode.SetPosition(1.0f, 2.0f, 3.0f);
    rxNode.SetPosition(41.0f, 2.0f, 3.0f);
    intfNode.SetPosition(42.0f, 2.0f, 3.0f);
    txNode.SetRadioRange(100.0f);
    SuccessOrQuit(otPlatRadioSetTransmitPower(&txNode.GetInstance(), 4));

    txEp = RadioEndpoint::FromNode(txNode);
    VerifyOrQuit(txEp.mId == txNode.GetId());
    VerifyOrQuit(txEp.mX == 1.0f);
    VerifyOrQuit(txEp.mY == 2.0f);
    VerifyOrQuit(txEp.mZ == 3.0f);
    VerifyOrQuit(txEp.mRadioRange == 100.0f);
    VerifyOrQuit(txEp.mTxPower == 4);
    VerifyOrQuit(txEp.mPowered);

    VerifyOrQuit(nexus.FindRadioEndpoint(txNode.GetId(), rxEp));
    VerifyOrQuit(rxEp.mId == txEp.mId);
    VerifyOrQuit(rxEp.mX == txEp.mX);
    VerifyOrQuit(rxEp.mY == txEp.mY);
    VerifyOrQuit(rxEp.mZ == txEp.mZ);
    VerifyOrQuit(rxEp.mRadioRange == txEp.mRadioRange);
    VerifyOrQuit(rxEp.mTxPower == txEp.mTxPower);
    VerifyOrQuit(rxEp.mPowered == txEp.mPowered);

    VerifyOrQuit(nexus.FindRadioEndpoint(rxNode.GetId(), rxEp));
    VerifyOrQuit(!nexus.FindRadioEndpoint(kInvalidNodeId, unknownEp));
    VerifyOrQuit(!nexus.FindRadioEndpoint(intfNode.GetId() + 1000, unknownEp));
    VerifyOrQuit(unknownEp.mId == kInvalidNodeId);

    for (RadioModel::Preset preset : kPresets)
    {
        params                       = RadioModel::Params::FromPreset(preset);
        params.mShadowFadingSigmaDb  = 0.0;
        params.mTimeFadingSigmaMaxDb = 0.0;
        model.SetParams(params);

        nodeRssi = model.ComputeRssi(txNode, rxNode);
        epRssi   = model.ComputeRssi(txEp, rxEp);
        VerifyOrQuit(epRssi == nodeRssi);
        VerifyOrQuit(model.ShouldDropPacket(txEp, rxEp, epRssi) == model.ShouldDropPacket(txNode, rxNode, nodeRssi));
        VerifyOrQuit(model.GetMaxSearchRadius(txEp) == model.GetMaxSearchRadius(txNode));
    }

    VerifyOrQuit(RadioModel::CalculateRssi(txEp, rxEp) == RadioModel::CalculateRssi(txNode, rxNode));
    VerifyOrQuit(RadioModel::GetMaxReachableDistance(txEp) == RadioModel::GetMaxReachableDistance(txNode));

    params                       = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);
    params.mShadowFadingSigmaDb  = 0.0;
    params.mTimeFadingSigmaMaxDb = 0.0;
    model.SetParams(params);

    model.BeginTx(txNode.GetId(), kChannel11, txEp.mTxPower);
    VerifyOrQuit(model.SampleChannelRssi(rxEp, kChannel11, nexus) ==
                 model.SampleChannelRssi(rxNode, kChannel11, nexus));
    VerifyOrQuit(model.EvaluateRxSuccess(txEp, rxEp, kChannel11, kPsduLen, epRssi, nexus, &epFcsError));
    VerifyOrQuit(model.EvaluateRxSuccess(txNode, rxNode, kChannel11, kPsduLen, nodeRssi, nexus, &nodeFcsError));
    VerifyOrQuit(epRssi == nodeRssi);
    VerifyOrQuit(!epFcsError && !nodeFcsError);

    VerifyOrQuit(!model.EvaluateRxSuccess(txEp, txEp, kChannel11, kPsduLen, epRssi, nexus, &epFcsError));
    VerifyOrQuit(epRssi == RadioModel::kRssiOutOfRange);
    VerifyOrQuit(!epFcsError);

    model.BeginTx(intfNode.GetId(), kChannel11, 0);
    VerifyOrQuit(model.SampleChannelRssi(rxEp, kChannel11, nexus) ==
                 model.SampleChannelRssi(rxNode, kChannel11, nexus));
    VerifyOrQuit(!model.EvaluateRxSuccess(txEp, rxEp, kChannel11, kPsduLen, epRssi, nexus, &epFcsError));
    VerifyOrQuit(!model.EvaluateRxSuccess(txNode, rxNode, kChannel11, kPsduLen, nodeRssi, nexus, &nodeFcsError));
    VerifyOrQuit(epRssi == nodeRssi);
    VerifyOrQuit(epFcsError && nodeFcsError);

    model.EndTx(intfNode.GetId(), kChannel11);
    model.EndTx(txNode.GetId(), kChannel11);

    SuccessOrQuit(nexus.SetNodePowered(txNode.GetId(), false));
    VerifyOrQuit(nexus.FindRadioEndpoint(txNode.GetId(), txEp));
    VerifyOrQuit(!txEp.mPowered);
    model.BeginTx(txNode.GetId(), kChannel11, 4);
    VerifyOrQuit(ApproxEqual(model.SampleChannelRssi(rxEp, kChannel11, nexus), params.mNoiseFloorDbm));
    model.EndTx(txNode.GetId(), kChannel11);

    removedId = intfNode.GetId();
    SuccessOrQuit(nexus.RemoveNode(removedId));
    VerifyOrQuit(!nexus.FindRadioEndpoint(removedId, unknownEp));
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
        VerifyOrQuit(scanner.mRadio.mEnergyScanning);
        nexus.AdvanceTime(200);
        VerifyOrQuit(scanCtx.mDone);
        VerifyOrQuit(scanCtx.mResults.GetLength() == 1);
        VerifyOrQuit(!scanner.mRadio.mEnergyScanning);
        VerifyOrQuit(scanner.mRadio.mState == Radio::kStateDisabled);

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

struct TimedPcapCapture : public Clearable<TimedPcapCapture>
{
    TimedPcapCapture(void) { Clear(); }

    uint32_t mTxCount;
    uint32_t mRxCount;
    uint64_t mLastTxNowUs;
    uint64_t mLastTxTimestampUs;
    uint16_t mLastTxLength;
    uint64_t mLastRxNowUs;
    uint64_t mLastRxTimestampUs;
    uint16_t mLastRxLength;
    int8_t   mLastRxRssi;
    uint8_t  mLastRxChannel;
};

static void HandleTimedPcapCallback(const otRadioFrame *aFrame, bool aIsTx, void *aContext)
{
    TimedPcapCapture &capture = *static_cast<TimedPcapCapture *>(aContext);

    if (aIsTx)
    {
        capture.mTxCount++;
        capture.mLastTxNowUs       = Core::Get().GetNowMicro64();
        capture.mLastTxTimestampUs = aFrame->mInfo.mTxInfo.mTimestamp;
        capture.mLastTxLength      = aFrame->mLength;
    }
    else
    {
        capture.mRxCount++;
        capture.mLastRxNowUs       = Core::Get().GetNowMicro64();
        capture.mLastRxTimestampUs = aFrame->mInfo.mRxInfo.mTimestamp;
        capture.mLastRxLength      = aFrame->mLength;
        capture.mLastRxRssi        = aFrame->mInfo.mRxInfo.mRssi;
        capture.mLastRxChannel     = aFrame->mChannel;
    }
}

static RadioModel::Params MakeDeterministicTimedParams(void)
{
    RadioModel::Params params = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);

    params.mShadowFadingSigmaDb  = 0.0;
    params.mTimeFadingSigmaMaxDb = 0.0;

    return params;
}

static void SetupRawRadioNode(Node &aNode, Mac::PanId aPanId, Mac::ShortAddress aShortAddr, uint8_t aChannel)
{
    aNode.Get<Mac::Mac>().SetEnabled(false);
    SuccessOrQuit(otPlatRadioEnable(&aNode.GetInstance()));
    otPlatRadioSetPanId(&aNode.GetInstance(), aPanId);
    otPlatRadioSetShortAddress(&aNode.GetInstance(), aShortAddr);
    SuccessOrQuit(otPlatRadioReceive(&aNode.GetInstance(), aChannel));
}

static void PrepareScheduledDataFrame(Node               &aNode,
                                      uint8_t             aChannel,
                                      Mac::PanId          aPanId,
                                      Mac::ShortAddress   aSrcAddr,
                                      Mac::ShortAddress   aDstAddr,
                                      bool                aAckRequest,
                                      bool                aCsmaCaEnabled,
                                      uint16_t            aPayloadLen,
                                      Mac::Frame::Version aVersion = Mac::Frame::kVersion2006)
{
    Mac::TxFrame                &txFrame = aNode.Get<ot::Radio::Radio>().GetScheduledTxFrame();
    Mac::TxFrame::BuildInfo      buildInfo;
    Mac::TxFrame::PayloadBuilder payloadBuilder;
    Mac::TxFrame::ParseInfo      frameInfo;

    buildInfo.mType    = Mac::Frame::kTypeData;
    buildInfo.mVersion = aVersion;
    buildInfo.mAddrs.mSource.SetShort(aSrcAddr);
    buildInfo.mAddrs.mDestination.SetShort(aDstAddr);
    buildInfo.mPanIds.SetBothSourceDestination(aPanId);

    txFrame.PrepareHeaders(buildInfo, payloadBuilder);
    for (uint16_t i = 0; i < aPayloadLen; i++)
    {
        SuccessOrQuit(payloadBuilder.AppendUint8(0x5a));
    }
    txFrame.FinishPayload(payloadBuilder);
    txFrame.SetAckRequest(aAckRequest);

    SuccessOrQuit(frameInfo.ParseFrom(txFrame, Mac::Frame::kParseAddrFields));
    frameInfo.WriteSequenceNum(1);

    txFrame.SetChannel(aChannel);
    txFrame.SetCsmaCaEnabled(aCsmaCaEnabled);
    txFrame.SetIsHeaderUpdated(true);
    txFrame.SetIsSecurityProcessed(true);
}

struct PhaseProbeContext
{
    Node               *mNode;
    Radio::TimedTxPhase mObservedPhase;
    otRadioState        mObservedState;
    int8_t              mObservedRssi;
    bool                mFired;
};

static void HandlePhaseProbe(void *aContext)
{
    PhaseProbeContext &probe = *static_cast<PhaseProbeContext *>(aContext);

    probe.mFired         = true;
    probe.mObservedPhase = probe.mNode->mRadio.mTimedTx.mPhase;
    probe.mObservedState = otPlatRadioGetState(&probe.mNode->GetInstance());
    probe.mObservedRssi  = otPlatRadioGetRssi(&probe.mNode->GetInstance());
}

static void HandleDummyActiveScan(otActiveScanResult *aResult, void *aContext)
{
    OT_UNUSED_VARIABLE(aResult);
    OT_UNUSED_VARIABLE(aContext);
}

struct AckJammerContext
{
    Node             *mInterferer;
    uint8_t           mChannel;
    Mac::PanId        mPanId;
    Mac::ShortAddress mAddr;
    uint32_t          mTriggeredCount;
    bool              mArmed;
};

static void HandleRxTriggerAckJammer(const otRadioFrame *aFrame, bool aIsTx, void *aContext)
{
    OT_UNUSED_VARIABLE(aFrame);

    AckJammerContext &ctx = *static_cast<AckJammerContext *>(aContext);

    if (!aIsTx && ctx.mArmed)
    {
        ctx.mArmed = false;
        ctx.mTriggeredCount++;
        PrepareScheduledDataFrame(*ctx.mInterferer, ctx.mChannel, ctx.mPanId, ctx.mAddr, 0xffff, false, false, 80);
        SuccessOrQuit(otPlatRadioScheduleTx(&ctx.mInterferer->GetInstance(), Core::Get().GetNowMicro64() + 50));
    }
}

static void TestTimedTxAirTimeAndAck(void)
{
    static constexpr uint8_t           kChannel       = 11;
    static constexpr Mac::PanId        kPanId         = 0x1234;
    static constexpr Mac::ShortAddress kTxAddr        = 0x1001;
    static constexpr Mac::ShortAddress kRxAddr        = 0x1002;
    static constexpr Mac::ShortAddress kIntfAddr      = 0x1003;
    static constexpr uint16_t          kPayloadLen    = 40;
    static constexpr uint16_t          kImmAckPsduLen = 5;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTimedTxAirTimeAndAck");

    {
        Core              nexus;
        Node             &txNode   = nexus.CreateNode();
        Node             &rxNode   = nexus.CreateNode();
        Node             &intfNode = nexus.CreateNode();
        TimedPcapCapture  rxCap;
        PhaseProbeContext probeCca;
        PhaseProbeContext probeAir;
        PhaseProbeContext probeTurnaround;
        PhaseProbeContext probeAckAir;
        PhaseProbeContext probeAfterAck;
        PhaseProbeContext probeAckTimeout;
        PhaseProbeContext probeAfterTimeout;
        uint64_t          startUs;
        uint64_t          txDurUs;
        uint64_t          immAckDurUs;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        rxNode.SetPosition(20.0f, 0.0f, 0.0f);
        intfNode.SetPosition(5.0f, 0.0f, 0.0f);

        SetupRawRadioNode(txNode, kPanId, kTxAddr, kChannel);
        SetupRawRadioNode(rxNode, kPanId, kRxAddr, kChannel);
        SetupRawRadioNode(intfNode, kPanId, kIntfAddr, kChannel);
        rxNode.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &rxCap);

        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kTxAddr, kRxAddr, false, true, kPayloadLen);
        txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());

        startUs = nexus.GetNowMicro64() + 200;
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));

        probeCca      = PhaseProbeContext{&txNode, Radio::kTimedTxIdle, OT_RADIO_STATE_DISABLED, 0, false};
        probeAir      = PhaseProbeContext{&txNode, Radio::kTimedTxIdle, OT_RADIO_STATE_DISABLED, 0, false};
        probeAfterAck = PhaseProbeContext{&txNode, Radio::kTimedTxIdle, OT_RADIO_STATE_DISABLED, 0, false};

        nexus.GetScheduler().ScheduleAt(startUs - 64, HandlePhaseProbe, &probeCca);
        nexus.GetScheduler().ScheduleAt(startUs + 100, HandlePhaseProbe, &probeAir);
        nexus.GetScheduler().ScheduleAt(startUs + txDurUs + 1, HandlePhaseProbe, &probeAfterAck);

        nexus.AdvanceTime(0);
        VerifyOrQuit(rxCap.mRxCount == 0);

        nexus.AdvanceTime(10);
        VerifyOrQuit(probeCca.mFired && (probeCca.mObservedPhase == Radio::kTimedTxCca));
        VerifyOrQuit(probeAir.mFired && (probeAir.mObservedPhase == Radio::kTimedTxAir));
        VerifyOrQuit(probeAfterAck.mFired && (probeAfterAck.mObservedPhase == Radio::kTimedTxIdle));

        VerifyOrQuit(rxCap.mRxCount == 1);
        VerifyOrQuit(rxCap.mLastRxTimestampUs == startUs);
        VerifyOrQuit(rxCap.mLastRxNowUs == startUs + txDurUs);
        VerifyOrQuit(txNode.mRadio.mScheduledTxFrame.mInfo.mTxInfo.mTimestamp == startUs);

        // CSMA-enabled scheduled TX with < kCcaDurationUs lead time aborts asynchronously without transmitting.
        rxCap.Clear();
        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kTxAddr, kRxAddr, false, true, kPayloadLen);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 50));
        VerifyOrQuit(txNode.mRadio.mScheduledTxPending);
        nexus.AdvanceTime(5);
        VerifyOrQuit(!txNode.mRadio.mScheduledTxPending);
        VerifyOrQuit(!txNode.mRadio.IsTimedTxActive());
        VerifyOrQuit(rxCap.mRxCount == 0);

        rxCap.Clear();
        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kTxAddr, kRxAddr, true, false, kPayloadLen,
                                  Mac::Frame::kVersion2006);
        txDurUs     = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        immAckDurUs = Radio::CalcFrameDurationUs(kImmAckPsduLen);

        startUs = nexus.GetNowMicro64() + 100;
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));

        probeTurnaround = PhaseProbeContext{&txNode, Radio::kTimedTxIdle, OT_RADIO_STATE_DISABLED, 0, false};
        probeAckAir     = PhaseProbeContext{&txNode, Radio::kTimedTxIdle, OT_RADIO_STATE_DISABLED, 0, false};
        probeAfterAck   = PhaseProbeContext{&txNode, Radio::kTimedTxIdle, OT_RADIO_STATE_DISABLED, 0, false};

        nexus.GetScheduler().ScheduleAt(startUs + txDurUs + 50, HandlePhaseProbe, &probeTurnaround);
        nexus.GetScheduler().ScheduleAt(startUs + txDurUs + Radio::kAckTurnaroundUs + 50, HandlePhaseProbe,
                                        &probeAckAir);
        nexus.GetScheduler().ScheduleAt(startUs + txDurUs + Radio::kAckTurnaroundUs + immAckDurUs + 1, HandlePhaseProbe,
                                        &probeAfterAck);

        nexus.AdvanceTime(10);
        VerifyOrQuit(rxCap.mRxCount == 1);
        VerifyOrQuit(rxCap.mLastRxTimestampUs == startUs);
        VerifyOrQuit(rxCap.mLastRxNowUs == startUs + txDurUs);
        VerifyOrQuit(probeTurnaround.mFired && (probeTurnaround.mObservedPhase == Radio::kTimedTxAckTurnaround));
        VerifyOrQuit(probeAckAir.mFired && (probeAckAir.mObservedPhase == Radio::kTimedTxAckAir));
        VerifyOrQuit(probeAfterAck.mFired && (probeAfterAck.mObservedPhase == Radio::kTimedTxIdle));
        VerifyOrQuit(!rxNode.mRadio.IsAckTxBusy());

        rxCap.Clear();
        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kTxAddr, kRxAddr, true, false, kPayloadLen,
                                  Mac::Frame::kVersion2015);
        txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        startUs = nexus.GetNowMicro64() + 100;

        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
        probeAckAir = PhaseProbeContext{&txNode, Radio::kTimedTxIdle, OT_RADIO_STATE_DISABLED, 0, false};
        nexus.GetScheduler().ScheduleAt(startUs + txDurUs + Radio::kAckTurnaroundUs + 50, HandlePhaseProbe,
                                        &probeAckAir);
        nexus.AdvanceTime(10);
        VerifyOrQuit(rxCap.mRxCount == 1);
        VerifyOrQuit(probeAckAir.mFired && (probeAckAir.mObservedPhase == Radio::kTimedTxAckAir));
        VerifyOrQuit(!txNode.mRadio.IsTimedTxActive());
        VerifyOrQuit(!rxNode.mRadio.IsAckTxBusy());

        rxCap.Clear();
        SuccessOrQuit(otPlatRadioSleep(&rxNode.GetInstance()));
        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kTxAddr, kRxAddr, true, false, kPayloadLen);
        txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        startUs = nexus.GetNowMicro64() + 100;
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));

        probeAckTimeout   = PhaseProbeContext{&txNode, Radio::kTimedTxIdle, OT_RADIO_STATE_DISABLED, 0, false};
        probeAfterTimeout = PhaseProbeContext{&txNode, Radio::kTimedTxIdle, OT_RADIO_STATE_DISABLED, 0, false};

        nexus.GetScheduler().ScheduleAt(startUs + txDurUs + Radio::kAckWaitTimeoutUs - 10, HandlePhaseProbe,
                                        &probeAckTimeout);
        nexus.GetScheduler().ScheduleAt(startUs + txDurUs + Radio::kAckWaitTimeoutUs + 1, HandlePhaseProbe,
                                        &probeAfterTimeout);

        nexus.AdvanceTime(10);
        VerifyOrQuit(rxCap.mRxCount == 0);
        VerifyOrQuit(probeAckTimeout.mFired && (probeAckTimeout.mObservedPhase == Radio::kTimedTxAckWaitTimeout));
        VerifyOrQuit(probeAfterTimeout.mFired && (probeAfterTimeout.mObservedPhase == Radio::kTimedTxIdle));
    }

    {
        Core             nexus;
        Node            &leader   = nexus.CreateNode();
        Node            &child    = nexus.CreateNode();
        Node            &interfer = nexus.CreateNode();
        TimedPcapCapture txCap;
        TimedPcapCapture rxCap;
        AckJammerContext jammerCtx;
        uint32_t         txAckBefore;
        uint32_t         txAckAfter;
        uint32_t         txRetriesBefore;

        nexus.SetRandomSeed(42);
        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        leader.SetPosition(0.0f, 0.0f, 0.0f);
        child.SetPosition(30.0f, 0.0f, 0.0f);
        interfer.SetPosition(2.0f, 0.0f, 0.0f);

        nexus.AdvanceTime(0);

        leader.Form();
        nexus.AdvanceTime(13 * 1000);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        child.Join(leader, Node::kAsMed);
        nexus.AdvanceTime(10 * 1000);
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

        SetupRawRadioNode(interfer, kPanId, kIntfAddr, leader.Get<Mac::Mac>().GetPanChannel());
        SuccessOrQuit(otPlatRadioSetTransmitPower(&interfer.GetInstance(), 10));

        leader.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &txCap);
        child.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &rxCap);

        txAckBefore = leader.Get<Mac::Mac>().GetCounters().mTxAcked;
        nexus.SendAndVerifyEchoRequest(leader, child.Get<Mle::Mle>().GetMeshLocalEid());
        txAckAfter = leader.Get<Mac::Mac>().GetCounters().mTxAcked;

        VerifyOrQuit(txAckAfter > txAckBefore);
        VerifyOrQuit(txCap.mTxCount > 0);
        VerifyOrQuit(rxCap.mRxCount > 0);
        VerifyOrQuit(rxCap.mLastRxNowUs >= rxCap.mLastRxTimestampUs);
        VerifyOrQuit((rxCap.mLastRxNowUs - rxCap.mLastRxTimestampUs) ==
                     Radio::CalcFrameDurationUs(rxCap.mLastRxLength));

        jammerCtx = AckJammerContext{&interfer, leader.Get<Mac::Mac>().GetPanChannel(), kPanId, kIntfAddr, 0, true};
        txRetriesBefore = leader.Get<Mac::Mac>().GetCounters().mTxRetry;
        child.Get<Mac::SubMac>().SetPcapCallback(HandleRxTriggerAckJammer, &jammerCtx);

        nexus.SendAndVerifyEchoRequest(leader, child.Get<Mle::Mle>().GetMeshLocalEid());
        VerifyOrQuit(jammerCtx.mTriggeredCount == 1);
        VerifyOrQuit(leader.Get<Mac::Mac>().GetCounters().mTxRetry > txRetriesBefore);
        child.Get<Mac::SubMac>().SetPcapCallback(nullptr, nullptr);

        {
            bool checkedRegularTxGuards = false;

            leader.SendEchoRequest(child.Get<Mle::Mle>().GetMeshLocalEid(), 0x89ab, 40);
            for (uint32_t step = 0; step < 50; step++)
            {
                if (leader.mRadio.IsTimedTxActive() && (leader.mRadio.mTimedTx.mTxType == Radio::kRegularTx))
                {
                    VerifyOrQuit(otPlatRadioGetState(&leader.GetInstance()) == OT_RADIO_STATE_TRANSMIT);
                    VerifyOrQuit(otPlatRadioSleep(&leader.GetInstance()) == kErrorBusy);
                    VerifyOrQuit(otPlatRadioReceive(&leader.GetInstance(), leader.Get<Mac::Mac>().GetPanChannel()) ==
                                 kErrorInvalidState);
                    VerifyOrQuit(otPlatRadioTransmit(&leader.GetInstance(),
                                                     otPlatRadioGetTransmitBuffer(&leader.GetInstance())) ==
                                 kErrorInvalidState);
                    VerifyOrQuit(otPlatRadioEnergyScan(&leader.GetInstance(), leader.Get<Mac::Mac>().GetPanChannel(),
                                                       10) == kErrorInvalidState);
                    VerifyOrQuit(otPlatRadioGetRssi(&leader.GetInstance()) == OT_RADIO_RSSI_INVALID);
                    checkedRegularTxGuards = true;
                    break;
                }
                nexus.AdvanceTime(1);
            }
            VerifyOrQuit(checkedRegularTxGuards);
            nexus.AdvanceTime(100);
            VerifyOrQuit(!leader.mRadio.IsTimedTxActive());
            VerifyOrQuit(otPlatRadioGetState(&leader.GetInstance()) == OT_RADIO_STATE_RECEIVE);
        }
    }
}

static void TestTimedTxCcaAndCollisions(void)
{
    static constexpr uint8_t           kChannel11 = 11;
    static constexpr uint8_t           kChannel15 = 15;
    static constexpr Mac::PanId        kPanId     = 0x2345;
    static constexpr Mac::ShortAddress kAddrA     = 0x2001;
    static constexpr Mac::ShortAddress kAddrB     = 0x2002;
    static constexpr Mac::ShortAddress kAddrC     = 0x2003;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTimedTxCcaAndCollisions");

    {
        Core             nexus;
        Node            &nodeA = nexus.CreateNode();
        Node            &nodeB = nexus.CreateNode();
        Node            &nodeC = nexus.CreateNode();
        TimedPcapCapture capC;
        uint64_t         startUs;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        nodeA.SetPosition(0.0f, 0.0f, 0.0f);
        nodeB.SetPosition(30.0f, 0.0f, 0.0f);
        nodeC.SetPosition(15.0f, 0.0f, 0.0f);

        SetupRawRadioNode(nodeA, kPanId, kAddrA, kChannel11);
        SetupRawRadioNode(nodeB, kPanId, kAddrB, kChannel11);
        SetupRawRadioNode(nodeC, kPanId, kAddrC, kChannel11);
        nodeC.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &capC);

        startUs = nexus.GetNowMicro64() + 200;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, 0x9999, false, false, 100);
        PrepareScheduledDataFrame(nodeB, kChannel11, kPanId, kAddrB, kAddrC, false, true, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeB.GetInstance(), startUs + 200));

        nexus.AdvanceTime(10);
        VerifyOrQuit(capC.mRxCount == 0);
        VerifyOrQuit(!nodeB.mRadio.IsTimedTxActive());

        SuccessOrQuit(otPlatRadioSetCcaEnergyDetectThreshold(&nodeB.GetInstance(), -20));
        nodeC.SetPosition(31.0f, 0.0f, 0.0f);
        startUs = nexus.GetNowMicro64() + 200;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, 0x9999, false, false, 100);
        PrepareScheduledDataFrame(nodeB, kChannel11, kPanId, kAddrB, kAddrC, false, true, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeB.GetInstance(), startUs + 200));

        nexus.AdvanceTime(10);
        VerifyOrQuit(capC.mRxCount == 1);
        VerifyOrQuit(capC.mLastRxTimestampUs == startUs + 200);

        capC.Clear();
        SuccessOrQuit(
            otPlatRadioSetCcaEnergyDetectThreshold(&nodeB.GetInstance(), Radio::kDefaultCcaEnergyDetectThreshold));
        startUs = nexus.GetNowMicro64() + 200;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, 0x9999, false, false, 100);
        PrepareScheduledDataFrame(nodeB, kChannel11, kPanId, kAddrB, kAddrC, false, false, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeB.GetInstance(), startUs + 200));

        nexus.AdvanceTime(10);
        VerifyOrQuit(capC.mRxCount == 1);
        VerifyOrQuit(capC.mLastRxTimestampUs == startUs + 200);

        capC.Clear();
        SuccessOrQuit(otPlatRadioReceive(&nodeC.GetInstance(), kChannel15));
        startUs = nexus.GetNowMicro64() + 200;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, 0x9999, false, false, 100);
        PrepareScheduledDataFrame(nodeB, kChannel15, kPanId, kAddrB, kAddrC, false, true, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeB.GetInstance(), startUs + 200));

        nexus.AdvanceTime(10);
        VerifyOrQuit(capC.mRxCount == 1);
        VerifyOrQuit(capC.mLastRxChannel == kChannel15);

        {
            Node            &scanner = nexus.CreateNode();
            TimedPcapCapture scanTxCap;
            uint32_t         ccaErrBefore;

            scanner.SetPosition(10.0f, 0.0f, 0.0f);
            scanner.Get<Mac::Mac>().SetEnabled(true);
            scanner.Get<Mac::Mac>().SetRxOnWhenIdle(true);
            scanner.Get<Mac::Mac>().SetMaxFrameRetriesDirect(0);
            IgnoreError(scanner.Get<Utils::ChannelMonitor>().Stop());
            SuccessOrQuit(scanner.Get<Mac::Mac>().SetPanChannel(kChannel11));
            scanner.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &scanTxCap);

            ccaErrBefore = scanner.Get<Mac::Mac>().GetCounters().mTxErrCca;

            // Keep channel busy longer than 5 max CSMA backoffs (36.8 ms).
            startUs = nexus.GetNowMicro64();
            for (uint32_t i = 0; i < 12; i++)
            {
                Node &jammer = nexus.CreateNode();

                jammer.SetPosition(1.0f, 0.0f, 0.0f);
                SetupRawRadioNode(jammer, kPanId, static_cast<Mac::ShortAddress>(0x3000 + i), kChannel11);
                PrepareScheduledDataFrame(jammer, kChannel11, kPanId, static_cast<Mac::ShortAddress>(0x3000 + i),
                                          0x9999, false, false, 100);
                SuccessOrQuit(otPlatRadioScheduleTx(&jammer.GetInstance(), startUs + (i * 3500ULL)));
            }

            SuccessOrQuit(
                otLinkActiveScan(&scanner.GetInstance(), 1UL << kChannel11, 20, HandleDummyActiveScan, nullptr));
            nexus.AdvanceTime(70);

            VerifyOrQuit(scanner.Get<Mac::Mac>().GetCounters().mTxErrCca > ccaErrBefore);
            VerifyOrQuit(scanTxCap.mTxCount == 0);
            VerifyOrQuit(otPlatRadioGetState(&scanner.GetInstance()) == OT_RADIO_STATE_RECEIVE);
        }
    }

    {
        Core             nexus;
        Node            &txA = nexus.CreateNode();
        Node            &txB = nexus.CreateNode();
        Node            &rxC = nexus.CreateNode();
        TimedPcapCapture capC;
        uint64_t         startUs;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        // txA (-150) and txB (+50) are 20 m apart (-76.6 dBm < -75 dBm CCA), so both pass CCA while
        // txB (-53.5 dBm at rxC) drives txA's SIR (-71.8 dBm at rxC) below -10 dB.
        txA.SetPosition(-150.0f, 0.0f, 0.0f);
        rxC.SetPosition(0.0f, 0.0f, 0.0f);
        txB.SetPosition(50.0f, 0.0f, 0.0f);

        SetupRawRadioNode(txA, kPanId, kAddrA, kChannel11);
        SetupRawRadioNode(txB, kPanId, kAddrB, kChannel11);
        SetupRawRadioNode(rxC, kPanId, kAddrC, kChannel11);
        rxC.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &capC);

        startUs = nexus.GetNowMicro64() + 200;
        PrepareScheduledDataFrame(txA, kChannel11, kPanId, kAddrA, kAddrC, false, true, 80);
        PrepareScheduledDataFrame(txB, kChannel11, kPanId, kAddrB, 0x9999, false, true, 80);
        SuccessOrQuit(otPlatRadioScheduleTx(&txA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&txB.GetInstance(), startUs + 5000));

        nexus.AdvanceTime(15);
        VerifyOrQuit(capC.mRxCount == 1);

        capC.Clear();
        startUs = nexus.GetNowMicro64() + 200;
        PrepareScheduledDataFrame(txA, kChannel11, kPanId, kAddrA, kAddrC, false, true, 80);
        PrepareScheduledDataFrame(txB, kChannel11, kPanId, kAddrB, 0x9999, false, true, 80);
        SuccessOrQuit(otPlatRadioScheduleTx(&txA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&txB.GetInstance(), startUs + 200));

        nexus.AdvanceTime(15);
        VerifyOrQuit(capC.mRxCount == 0);

        capC.Clear();
        startUs = nexus.GetNowMicro64() + 200;
        PrepareScheduledDataFrame(txA, kChannel11, kPanId, kAddrA, kAddrC, false, true, 80);
        PrepareScheduledDataFrame(txB, kChannel15, kPanId, kAddrB, 0x9999, false, true, 80);
        SuccessOrQuit(otPlatRadioScheduleTx(&txA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&txB.GetInstance(), startUs + 200));

        nexus.AdvanceTime(15);
        VerifyOrQuit(capC.mRxCount == 1);
    }

    {
        Core             nexus;
        Node            &nodeA = nexus.CreateNode();
        Node            &nodeB = nexus.CreateNode();
        TimedPcapCapture capA;
        TimedPcapCapture capB;
        uint64_t         startUs;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        nodeA.SetPosition(0.0f, 0.0f, 0.0f);
        nodeB.SetPosition(10.0f, 0.0f, 0.0f);

        SetupRawRadioNode(nodeA, kPanId, kAddrA, kChannel11);
        SetupRawRadioNode(nodeB, kPanId, kAddrB, kChannel11);
        nodeA.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &capA);
        nodeB.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &capB);

        startUs = nexus.GetNowMicro64() + 100;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, false, false, 80);
        PrepareScheduledDataFrame(nodeB, kChannel11, kPanId, kAddrB, kAddrA, false, false, 80);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeB.GetInstance(), startUs + 500));

        nexus.AdvanceTime(10);
        VerifyOrQuit(capA.mRxCount == 0);
        VerifyOrQuit(capB.mRxCount == 0);

        startUs = nexus.GetNowMicro64() + 100;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, false, false, 100);
        PrepareScheduledDataFrame(nodeB, kChannel11, kPanId, kAddrB, kAddrA, false, false, 10);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeB.GetInstance(), startUs + 100));

        nexus.AdvanceTime(10);
        VerifyOrQuit(capA.mRxCount == 0);
        VerifyOrQuit(capB.mRxCount == 0);

        SuccessOrQuit(otPlatRadioEnergyScan(&nodeB.GetInstance(), kChannel11, 20));
        startUs = nexus.GetNowMicro64() + 100;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, false, false, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));

        nexus.AdvanceTime(25);
        VerifyOrQuit(capB.mRxCount == 0);
        VerifyOrQuit(!nodeB.mRadio.mEnergyScanning);

        SuccessOrQuit(otPlatRadioSleep(&nodeB.GetInstance()));
        startUs = nexus.GetNowMicro64() + 100;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, false, false, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));

        nexus.AdvanceTime(10);
        VerifyOrQuit(capB.mRxCount == 0);

        SuccessOrQuit(otPlatRadioDisable(&nodeB.GetInstance()));
        startUs = nexus.GetNowMicro64() + 100;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, false, false, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));

        nexus.AdvanceTime(10);
        VerifyOrQuit(capB.mRxCount == 0);

        SuccessOrQuit(otPlatRadioEnable(&nodeB.GetInstance()));
        SuccessOrQuit(otPlatRadioReceive(&nodeB.GetInstance(), kChannel11));
        SuccessOrQuit(nexus.SetNodePowered(nodeB.GetId(), false));
        startUs = nexus.GetNowMicro64() + 100;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, false, false, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));

        nexus.AdvanceTime(10);
        VerifyOrQuit(capB.mRxCount == 0);
    }
}

static void TestLiveEnergyScanWithTimedTx(void)
{
    static constexpr uint8_t           kChannel11    = 11;
    static constexpr uint8_t           kChannel12    = 12;
    static constexpr uint8_t           kChannel15    = 15;
    static constexpr uint32_t          kChannelMask  = (1UL << kChannel11) | (1UL << kChannel12) | (1UL << kChannel15);
    static constexpr uint16_t          kScanDuration = 50;
    static constexpr Mac::PanId        kPanId        = 0x3456;
    static constexpr Mac::ShortAddress kTxAddr       = 0x3001;

    Core               nexus;
    Node              &scanner = nexus.CreateNode();
    Node              &txNode  = nexus.CreateNode();
    RadioModel::Params params  = MakeDeterministicTimedParams();
    EnergyScanContext  scanCtx;
    int8_t             noiseFloorRssi;
    int8_t             expectedCh12Rssi;
    uint64_t           startUs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestLiveEnergyScanWithTimedTx");

    scanner.SetPosition(0.0f, 0.0f, 0.0f);
    txNode.SetPosition(50.0f, 0.0f, 0.0f);

    nexus.GetRadioModel().SetParams(params);
    noiseFloorRssi = ClipRssiToInt8(params.mNoiseFloorDbm);
    expectedCh12Rssi =
        ClipRssiToInt8(AddSignalPowersDbm(ComputeIndoorRssi3gpp(50.0, 0.0, params), params.mNoiseFloorDbm));
    VerifyOrQuit(expectedCh12Rssi > noiseFloorRssi);

    nexus.AdvanceTime(0);
    scanner.Get<Mac::Mac>().SetEnabled(true);
    scanner.Get<Mac::Mac>().SetRxOnWhenIdle(true);
    IgnoreError(scanner.Get<Utils::ChannelMonitor>().Stop());
    SuccessOrQuit(scanner.Get<Mac::Mac>().SetPanChannel(kChannel11));

    SetupRawRadioNode(txNode, kPanId, kTxAddr, kChannel12);

    scanCtx.Clear();
    startUs = nexus.GetNowMicro64();
    SuccessOrQuit(
        otLinkEnergyScan(&scanner.GetInstance(), kChannelMask, kScanDuration, HandleLinkEnergyScanResult, &scanCtx));

    PrepareScheduledDataFrame(txNode, kChannel12, kPanId, kTxAddr, 0xffff, false, false, 60);
    SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs + (65ULL * 1000ULL)));

    nexus.AdvanceTime(3 * kScanDuration);
    VerifyOrQuit(scanCtx.mDone);
    VerifyOrQuit(scanCtx.mResults.GetLength() == 3);
    VerifyOrQuit((scanCtx.mResults[0].mChannel == kChannel11) && (scanCtx.mResults[0].mMaxRssi == noiseFloorRssi));
    VerifyOrQuit((scanCtx.mResults[1].mChannel == kChannel12) && (scanCtx.mResults[1].mMaxRssi == expectedCh12Rssi));
    VerifyOrQuit((scanCtx.mResults[2].mChannel == kChannel15) && (scanCtx.mResults[2].mMaxRssi == noiseFloorRssi));
}

static void TestTimedScheduledTxAndCsl(void)
{
    static constexpr uint8_t           kChannel11   = 11;
    static constexpr uint8_t           kChannel15   = 15;
    static constexpr Mac::PanId        kPanId       = 0x4567;
    static constexpr Mac::ShortAddress kAddrA       = 0x4001;
    static constexpr Mac::ShortAddress kAddrB       = 0x4002;
    static constexpr uint32_t          kFormTime    = 13 * 1000;
    static constexpr uint32_t          kAttachTime  = 20 * 1000;
    static constexpr uint32_t          kCslSyncTime = 5 * 1000;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTimedScheduledTxAndCsl");

    {
        Core             nexus;
        Node            &nodeA = nexus.CreateNode();
        Node            &nodeB = nexus.CreateNode();
        TimedPcapCapture capB;
        uint64_t         startUs;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        nodeA.SetPosition(0.0f, 0.0f, 0.0f);
        nodeB.SetPosition(10.0f, 0.0f, 0.0f);

        SetupRawRadioNode(nodeA, kPanId, kAddrA, kChannel15);
        SetupRawRadioNode(nodeB, kPanId, kAddrB, kChannel11);
        nodeB.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &capB);

        startUs = nexus.GetNowMicro64() + 500;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, false, false, 100);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
        nexus.AdvanceTime(1);

        VerifyOrQuit(nodeA.mRadio.mTimedTx.mPhase == Radio::kTimedTxAir);
        VerifyOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), nexus.GetNowMicro64() + 5000) == kErrorBusy);
        VerifyOrQuit(otPlatRadioCancelScheduledTx(&nodeA.GetInstance()) == kErrorBusy);
        VerifyOrQuit(otPlatRadioEnergyScan(&nodeA.GetInstance(), kChannel11, 10) == kErrorInvalidState);
        VerifyOrQuit(otPlatRadioGetRssi(&nodeA.GetInstance()) == OT_RADIO_RSSI_INVALID);

        SuccessOrQuit(otPlatRadioSleep(&nodeA.GetInstance()));
        VerifyOrQuit(nodeA.mRadio.mTimedTx.mPhase == Radio::kTimedTxAir);

        nexus.AdvanceTime(10);
        VerifyOrQuit(!nodeA.mRadio.IsTimedTxActive());
        VerifyOrQuit(capB.mRxCount == 1);
        VerifyOrQuit(otPlatRadioGetState(&nodeA.GetInstance()) == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(nodeA.mRadio.mChannel == kChannel15);

        capB.Clear();
        startUs = nexus.GetNowMicro64() + 500;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, false, false, 100);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
        nexus.AdvanceTime(1);
        VerifyOrQuit(nodeA.mRadio.mTimedTx.mPhase == Radio::kTimedTxAir);
        SuccessOrQuit(otPlatRadioReceive(&nodeA.GetInstance(), 20));
        nexus.AdvanceTime(10);
        VerifyOrQuit(capB.mRxCount == 1);
        VerifyOrQuit(otPlatRadioGetState(&nodeA.GetInstance()) == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(nodeA.mRadio.mChannel == 20);

        capB.Clear();
        SuccessOrQuit(otPlatRadioEnergyScan(&nodeA.GetInstance(), kChannel11, 20));
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, false, false, 20);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), nexus.GetNowMicro64() + 2000));
        nexus.AdvanceTime(25);
        VerifyOrQuit(!nodeA.mRadio.mScheduledTxPending);
        VerifyOrQuit(!nodeA.mRadio.mEnergyScanning);
        VerifyOrQuit(capB.mRxCount == 0);

        capB.Clear();
        SuccessOrQuit(otPlatRadioReceive(&nodeA.GetInstance(), kChannel11));
        startUs = nexus.GetNowMicro64() + 100;
        PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, false, false, 100);
        SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
        nexus.AdvanceTime(1);
        VerifyOrQuit(nodeA.mRadio.mTimedTx.mPhase == Radio::kTimedTxAir);
        nodeA.mRadio.mScheduledTxPending = true;
        nodeA.mRadio.mScheduledTxTime    = nexus.GetNowMicro64() + 100;
        nexus.ScheduleRadioTx(nodeA);
        nexus.AdvanceTime(10);
        VerifyOrQuit(!nodeA.mRadio.mScheduledTxPending);
        VerifyOrQuit(!nodeA.mRadio.IsTimedTxActive());
        VerifyOrQuit(capB.mRxCount == 1);

        // Verify lowering mTxPower mid-TX does not prune reachable receivers via GetMaxSearchRadius().
        {
            RadioModel::Params origParams = nexus.GetRadioModel().GetParams();
            RadioModel::Params ituParams  = MakeDeterministicTimedParams();

            ituParams.mNlosExponentDb  = 0.0;
            ituParams.mNlosFixedLossDb = 0.0;
            ituParams.mExponentDb      = 30.0;
            ituParams.mFixedLossDb     = 40.0;
            nexus.GetRadioModel().SetParams(ituParams);

            // At 150 units (15 m), pathloss is 40 + 30*log10(15) = 75.3 dB: reachable at +10 dBm (-65.3 dBm),
            // unreachable at -20 dBm (-95.3 dBm < -92 dBm sensitivity).
            nodeB.SetPosition(150.0f, 0.0f, 0.0f);
            capB.Clear();
            SuccessOrQuit(otPlatRadioSetTransmitPower(&nodeA.GetInstance(), 10));
            startUs = nexus.GetNowMicro64() + 200;
            PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, false, false, 100);
            SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
            nexus.AdvanceTime(1);
            VerifyOrQuit(nodeA.mRadio.mTimedTx.mPhase == Radio::kTimedTxAir);
            SuccessOrQuit(otPlatRadioSetTransmitPower(&nodeA.GetInstance(), -20));
            nexus.AdvanceTime(10);
            VerifyOrQuit(capB.mRxCount == 1);

            SuccessOrQuit(otPlatRadioSetTransmitPower(&nodeA.GetInstance(), 0));
            nodeB.SetPosition(10.0f, 0.0f, 0.0f);
            nexus.GetRadioModel().SetParams(origParams);
        }

        // Verify otPlatRadioEnergyScan() rejects kErrorBusy during ACK turnaround.
        {
            uint64_t txDurUs;

            PrepareScheduledDataFrame(nodeA, kChannel11, kPanId, kAddrA, kAddrB, true, false, 20);
            txDurUs = Radio::CalcFrameDurationUs(nodeA.mRadio.mScheduledTxFrame.GetLength());
            startUs = nexus.GetNowMicro64() + (2000ULL - txDurUs - 100ULL);
            SuccessOrQuit(otPlatRadioScheduleTx(&nodeA.GetInstance(), startUs));
            nexus.AdvanceTime(2);
            VerifyOrQuit(nodeA.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckTurnaround);
            VerifyOrQuit(nodeB.mRadio.mPendingAckCount == 1);
            VerifyOrQuit(otPlatRadioEnergyScan(&nodeB.GetInstance(), kChannel11, 10) == kErrorBusy);
            nexus.AdvanceTime(5);
            VerifyOrQuit(!nodeA.mRadio.IsTimedTxActive());
            VerifyOrQuit(!nodeB.mRadio.IsAckTxBusy());
        }

        // Verify regular MAC TX started during active scheduled TX defers cleanly without asserting.
        {
            Node            &macTx = nexus.CreateNode();
            TimedPcapCapture rxAllCap;
            bool             sawDeferredRegularTx = false;
            uint32_t         beaconCountBefore;

            macTx.SetPosition(0.0f, 0.0f, 0.0f);
            macTx.Get<Mac::Mac>().SetEnabled(true);
            macTx.Get<Mac::Mac>().SetRxOnWhenIdle(true);
            IgnoreError(macTx.Get<Utils::ChannelMonitor>().Stop());
            SuccessOrQuit(macTx.Get<Mac::Mac>().SetPanChannel(kChannel11));
            macTx.Get<Mac::Mac>().SetPanId(kPanId);
            macTx.Get<Mac::Mac>().SetShortAddress(kAddrA);

            otPlatRadioSetPromiscuous(&nodeB.GetInstance(), true);
            nodeB.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &rxAllCap);

            beaconCountBefore = macTx.Get<Mac::Mac>().GetCounters().mTxBeaconRequest;

            startUs = nexus.GetNowMicro64() + 500;
            PrepareScheduledDataFrame(macTx, kChannel11, kPanId, kAddrA, kAddrB, false, false, 110);
            SuccessOrQuit(otPlatRadioScheduleTx(&macTx.GetInstance(), startUs));
            nexus.AdvanceTime(1);
            VerifyOrQuit(macTx.mRadio.mTimedTx.mPhase == Radio::kTimedTxAir);

            SuccessOrQuit(
                otLinkActiveScan(&macTx.GetInstance(), 1UL << kChannel11, 20, HandleDummyActiveScan, nullptr));

            for (uint32_t step = 0; step < 5; step++)
            {
                if (macTx.mRadio.IsTimedTxActive() && (macTx.mRadio.mTimedTx.mTxType == Radio::kScheduledTx) &&
                    (macTx.mRadio.mState == Radio::kStateTransmit))
                {
                    sawDeferredRegularTx = true;
                    break;
                }
                nexus.AdvanceTime(1);
            }

            VerifyOrQuit(sawDeferredRegularTx);
            nexus.AdvanceTime(40);
            VerifyOrQuit(!macTx.mRadio.IsTimedTxActive());
            VerifyOrQuit(otPlatRadioGetState(&macTx.GetInstance()) == OT_RADIO_STATE_RECEIVE);
            VerifyOrQuit(macTx.Get<Mac::Mac>().GetCounters().mTxBeaconRequest > beaconCountBefore);
            VerifyOrQuit(rxAllCap.mRxCount == 2);
        }
    }

    {
        Core   nexus;
        Node  &leader = nexus.CreateNode();
        Node  &ssed   = nexus.CreateNode();
        Child *child;

        nexus.SetRandomSeed(42);
        nexus.GetRadioModel().SetPreset(RadioModel::kMidisc);

        leader.SetName("LEADER");
        ssed.SetName("SSED");
        leader.SetPosition(0.0f, 0.0f, 0.0f);
        ssed.SetPosition(25.0f, 0.0f, 0.0f);
        leader.SetRadioRange(100.0f);
        ssed.SetRadioRange(100.0f);

        nexus.AdvanceTime(0);

        leader.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        ssed.Join(leader, Node::kAsSed);
        nexus.AdvanceTime(kAttachTime);
        VerifyOrQuit(ssed.Get<Mle::Mle>().IsChild());

        ssed.Get<Mle::Mle>().SetCslPeriod(kCslPeriod500ms);
        nexus.AdvanceTime(kCslSyncTime);
        VerifyOrQuit(ssed.Get<Mac::Mac>().IsCslEnabled());

        child = leader.Get<ChildTable>().FindChild(ssed.Get<Mac::Mac>().GetExtAddress(), Child::kInStateValid);
        VerifyOrQuit((child != nullptr) && child->IsCslSynchronized());

        nexus.SendAndVerifyEchoRequest(leader, ssed.Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 2 * 500);
        nexus.SendAndVerifyEchoRequest(ssed, leader.Get<Mle::Mle>().GetMeshLocalEid(), 16, 64, 2 * 500);
    }
}

static void TestTimedTxLifecycleAndPresetSwitch(void)
{
    static constexpr uint8_t           kChannel = 11;
    static constexpr Mac::PanId        kPanId   = 0x5678;
    static constexpr Mac::ShortAddress kTxAddr  = 0x5001;
    static constexpr Mac::ShortAddress kRxAddr  = 0x5002;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTimedTxLifecycleAndPresetSwitch");

    {
        Core             nexus;
        Node            &txNode = nexus.CreateNode();
        Node            &rxNode = nexus.CreateNode();
        RadioModel      &model  = nexus.GetRadioModel();
        TimedPcapCapture rxCap;
        uint64_t         txDurUs;
        uint64_t         startUs;

        model.SetParams(MakeDeterministicTimedParams());
        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        rxNode.SetPosition(20.0f, 0.0f, 0.0f);

        SetupRawRadioNode(txNode, kPanId, kTxAddr, kChannel);
        SetupRawRadioNode(rxNode, kPanId, kRxAddr, kChannel);
        rxNode.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &rxCap);

        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kTxAddr, kRxAddr, true, true, 40);
        startUs = nexus.GetNowMicro64() + 1050;
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
        nexus.AdvanceTime(1);
        VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxCca);
        SuccessOrQuit(otPlatRadioDisable(&txNode.GetInstance()));
        VerifyOrQuit(!txNode.mRadio.IsTimedTxActive());
        nexus.AdvanceTime(10);
        VerifyOrQuit(rxCap.mRxCount == 0);

        SuccessOrQuit(otPlatRadioEnable(&txNode.GetInstance()));
        SuccessOrQuit(otPlatRadioReceive(&txNode.GetInstance(), kChannel));
        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kTxAddr, kRxAddr, true, false, 100);
        startUs = nexus.GetNowMicro64() + 200;
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
        nexus.AdvanceTime(1);
        VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxAir);
        VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) > ClipRssiToInt8(model.GetParams().mNoiseFloorDbm));
        SuccessOrQuit(nexus.SetNodePowered(txNode.GetId(), false));
        VerifyOrQuit(!txNode.mRadio.IsTimedTxActive());
        VerifyOrQuit(otPlatRadioGetRssi(&rxNode.GetInstance()) == ClipRssiToInt8(model.GetParams().mNoiseFloorDbm));
        nexus.AdvanceTime(10);
        VerifyOrQuit(rxCap.mRxCount == 0);

        SuccessOrQuit(nexus.SetNodePowered(txNode.GetId(), true));
        SetupRawRadioNode(txNode, kPanId, kTxAddr, kChannel);
        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kTxAddr, kRxAddr, true, false, 20);
        txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        startUs = nexus.GetNowMicro64() + (2000ULL - txDurUs - 100ULL);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
        nexus.AdvanceTime(2);
        VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckTurnaround);
        VerifyOrQuit(rxNode.mRadio.mPendingAckCount == 1);
        SuccessOrQuit(otPlatRadioDisable(&rxNode.GetInstance()));
        VerifyOrQuit(!rxNode.mRadio.IsAckTxBusy());
        VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckWaitTimeout);
        nexus.AdvanceTime(5);
        VerifyOrQuit(!txNode.mRadio.IsTimedTxActive());

        SetupRawRadioNode(rxNode, kPanId, kRxAddr, kChannel);
        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kTxAddr, kRxAddr, true, false, 20);
        txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        startUs = nexus.GetNowMicro64() + (2000ULL - txDurUs - Radio::kAckTurnaroundUs - 100ULL);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
        nexus.AdvanceTime(2);
        VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckAir);
        VerifyOrQuit(rxNode.mRadio.mAckOnAirCount == 1);
        rxNode.mRadio.Reset();
        VerifyOrQuit(!rxNode.mRadio.IsAckTxBusy());
        VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckWaitTimeout);
        nexus.AdvanceTime(5);
        VerifyOrQuit(!txNode.mRadio.IsTimedTxActive());

        SetupRawRadioNode(rxNode, kPanId, kRxAddr, kChannel);
        PrepareScheduledDataFrame(txNode, kChannel, kPanId, kTxAddr, kRxAddr, true, false, 20);
        txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        startUs = nexus.GetNowMicro64() + (2000ULL - txDurUs - Radio::kAckTurnaroundUs - 100ULL);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
        nexus.AdvanceTime(2);
        VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckAir);
        SuccessOrQuit(nexus.RemoveNode(rxNode.GetId()));
        VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckWaitTimeout);
        nexus.AdvanceTime(5);
        VerifyOrQuit(!txNode.mRadio.IsTimedTxActive());

        {
            Node &rxNode2 = nexus.CreateNode();

            rxNode2.SetPosition(20.0f, 0.0f, 0.0f);
            SetupRawRadioNode(rxNode2, kPanId, kRxAddr, kChannel);

            PrepareScheduledDataFrame(txNode, kChannel, kPanId, kTxAddr, kRxAddr, true, false, 20);
            txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
            startUs = nexus.GetNowMicro64() + (2000ULL - txDurUs - Radio::kAckTurnaroundUs - 100ULL);
            SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
            nexus.AdvanceTime(2);
            VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckAir);
            VerifyOrQuit(rxNode2.mRadio.mAckOnAirCount == 1);

            SuccessOrQuit(nexus.RemoveNode(txNode.GetId()));
            VerifyOrQuit(!rxNode2.mRadio.IsAckTxBusy());
            VerifyOrQuit(model.BeginEnergyScan(rxNode2.GetId(), kChannel, -95.0));
            VerifyOrQuit(model.EndEnergyScan(rxNode2.GetId(), kChannel) != OT_RADIO_RSSI_INVALID);
            SuccessOrQuit(nexus.RemoveNode(rxNode2.GetId()));
            nexus.AdvanceTime(5);
        }

        {
            Node &rx3 = nexus.CreateNode();

            rx3.SetPosition(20.0f, 0.0f, 0.0f);
            SetupRawRadioNode(rx3, kPanId, kRxAddr, kChannel);

            {
                Node &tx3 = nexus.CreateNode();

                tx3.SetPosition(0.0f, 0.0f, 0.0f);
                SetupRawRadioNode(tx3, kPanId, kTxAddr, kChannel);
                PrepareScheduledDataFrame(tx3, kChannel, kPanId, kTxAddr, kRxAddr, true, true, 40);
                SuccessOrQuit(otPlatRadioScheduleTx(&tx3.GetInstance(), nexus.GetNowMicro64() + 1050));
                nexus.AdvanceTime(1);
                VerifyOrQuit(tx3.mRadio.mTimedTx.mPhase == Radio::kTimedTxCca);
                SuccessOrQuit(nexus.RemoveNode(tx3.GetId()));
                nexus.AdvanceTime(10);
            }

            {
                Node &tx4 = nexus.CreateNode();

                tx4.SetPosition(0.0f, 0.0f, 0.0f);
                SetupRawRadioNode(tx4, kPanId, kTxAddr, kChannel);
                PrepareScheduledDataFrame(tx4, kChannel, kPanId, kTxAddr, kRxAddr, true, false, 20);
                txDurUs = Radio::CalcFrameDurationUs(tx4.mRadio.mScheduledTxFrame.GetLength());
                startUs = nexus.GetNowMicro64() + (2000ULL - txDurUs - 100ULL);
                SuccessOrQuit(otPlatRadioScheduleTx(&tx4.GetInstance(), startUs));
                nexus.AdvanceTime(2);
                VerifyOrQuit(tx4.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckTurnaround);
                VerifyOrQuit(rx3.mRadio.mPendingAckCount == 1);
                SuccessOrQuit(nexus.RemoveNode(tx4.GetId()));
                VerifyOrQuit(!rx3.mRadio.IsAckTxBusy());
                nexus.AdvanceTime(5);
            }

            {
                Node &tx5 = nexus.CreateNode();

                tx5.SetPosition(0.0f, 0.0f, 0.0f);
                SetupRawRadioNode(tx5, kPanId, kTxAddr, kChannel);
                PrepareScheduledDataFrame(tx5, kChannel, kPanId, kTxAddr, kRxAddr, true, false, 20);
                txDurUs = Radio::CalcFrameDurationUs(tx5.mRadio.mScheduledTxFrame.GetLength());
                startUs = nexus.GetNowMicro64() + (2000ULL - txDurUs - Radio::kAckTurnaroundUs - 100ULL);
                SuccessOrQuit(otPlatRadioScheduleTx(&tx5.GetInstance(), startUs));
                nexus.AdvanceTime(2);
                VerifyOrQuit(tx5.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckAir);
                VerifyOrQuit(rx3.mRadio.mAckOnAirCount == 1);
                model.SetPreset(RadioModel::kInstantDefault);
                nexus.AdvanceTime(5);
                VerifyOrQuit(!tx5.mRadio.IsTimedTxActive());
                VerifyOrQuit(!rx3.mRadio.IsAckTxBusy());
                model.SetParams(MakeDeterministicTimedParams());

                // Timed -> instant switch while CSMA-enabled scheduled TX is pending still executes at exact aTxTime.
                {
                    TimedPcapCapture rx3Cap;

                    rx3.Get<Mac::SubMac>().SetPcapCallback(HandleTimedPcapCallback, &rx3Cap);
                    PrepareScheduledDataFrame(tx5, kChannel, kPanId, kTxAddr, kRxAddr, false, true, 20);
                    startUs = nexus.GetNowMicro64() + 2000;
                    SuccessOrQuit(otPlatRadioScheduleTx(&tx5.GetInstance(), startUs));
                    nexus.AdvanceTime(1);
                    model.SetPreset(RadioModel::kInstantDefault);
                    nexus.AdvanceTime(5);
                    VerifyOrQuit(rx3Cap.mRxCount == 1);
                    VerifyOrQuit(rx3Cap.mLastRxTimestampUs == startUs);
                    rx3.Get<Mac::SubMac>().SetPcapCallback(nullptr, nullptr);
                    model.SetParams(MakeDeterministicTimedParams());
                }
            }
        }

        {
            Node    &tx2 = nexus.CreateNode();
            uint64_t nextUs;

            SetupRawRadioNode(tx2, kPanId, kTxAddr, kChannel);
            PrepareScheduledDataFrame(tx2, kChannel, kPanId, kTxAddr, kRxAddr, true, false, 100);
            SuccessOrQuit(otPlatRadioScheduleTx(&tx2.GetInstance(), nexus.GetNowMicro64() + 200));
            nexus.AdvanceTime(1);
            VerifyOrQuit(tx2.mRadio.mTimedTx.mPhase == Radio::kTimedTxAir);

            nexus.Reset();
            VerifyOrQuit(!nexus.GetScheduler().GetNextEventTimeUs(nextUs));
            nexus.AdvanceTime(10);
        }
    }

    {
        Core               nexus;
        Node              &leader = nexus.CreateNode();
        Node              &child  = nexus.CreateNode();
        RadioModel        &model  = nexus.GetRadioModel();
        RadioModel::Params timedParams;

        nexus.SetRandomSeed(42);
        timedParams = MakeDeterministicTimedParams();
        model.SetParams(timedParams);

        leader.SetPosition(0.0f, 0.0f, 0.0f);
        child.SetPosition(20.0f, 0.0f, 0.0f);

        nexus.AdvanceTime(0);

        leader.Form();
        nexus.AdvanceTime(13 * 1000);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        child.Join(leader, Node::kAsMed);
        nexus.AdvanceTime(10 * 1000);
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

        {
            static constexpr uint16_t kPingId = 0x7777;

            bool switched = false;

            leader.SendEchoRequest(child.Get<Mle::Mle>().GetMeshLocalEid(), kPingId, 40);
            for (uint32_t step = 0; step < 50; step++)
            {
                if (leader.mRadio.IsTimedTxActive())
                {
                    model.SetPreset(RadioModel::kInstantDefault);
                    switched = true;
                    break;
                }
                nexus.AdvanceTime(1);
            }
            VerifyOrQuit(switched);
            nexus.AdvanceTime(500);
            VerifyOrQuit(!leader.mRadio.IsTimedTxActive());
            VerifyOrQuit(!leader.Get<Mac::SubMac>().IsTransmittingOrScanning());
            VerifyOrQuit(!child.mRadio.IsAckTxBusy());

            nexus.SendAndVerifyEchoRequest(leader, child.Get<Mle::Mle>().GetMeshLocalEid());

            model.SetParams(timedParams);
            nexus.SendAndVerifyEchoRequest(leader, child.Get<Mle::Mle>().GetMeshLocalEid());
        }
    }
}

static void TestTimedMeshConvergence(void)
{
    static constexpr uint32_t kFormTime           = 13 * 1000;
    static constexpr uint32_t kAttachToRouterTime = 200 * 1000;
    static constexpr uint32_t kAttachAsChildTime  = 20 * 1000;

    static const RadioModel::Preset kPresets[] = {RadioModel::kMutualInterference, RadioModel::kMidisc};

    Log("---------------------------------------------------------------------------------------");
    Log("TestTimedMeshConvergence");

    for (RadioModel::Preset preset : kPresets)
    {
        Core  nexus;
        Node &leader  = nexus.CreateNode();
        Node &router1 = nexus.CreateNode();
        Node &router2 = nexus.CreateNode();
        Node &med     = nexus.CreateNode();
        Node &sed     = nexus.CreateNode();

        nexus.SetRandomSeed(42);
        nexus.GetRadioModel().SetPreset(preset);

        leader.SetName("LEADER");
        router1.SetName("ROUTER_1");
        router2.SetName("ROUTER_2");
        med.SetName("MED");
        sed.SetName("SED");

        leader.SetPosition(0.0f, 0.0f, 0.0f);
        router1.SetPosition(20.0f, 0.0f, 0.0f);
        router2.SetPosition(0.0f, 20.0f, 0.0f);
        med.SetPosition(20.0f, 20.0f, 0.0f);
        sed.SetPosition(-20.0f, 0.0f, 0.0f);

        if (preset == RadioModel::kMidisc)
        {
            leader.SetRadioRange(100.0f);
            router1.SetRadioRange(100.0f);
            router2.SetRadioRange(100.0f);
            med.SetRadioRange(100.0f);
            sed.SetRadioRange(100.0f);
        }

        nexus.AdvanceTime(0);

        leader.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        router1.Join(leader, Node::kAsFtd);
        router2.Join(leader, Node::kAsFtd);
        nexus.AdvanceTime(kAttachToRouterTime);
        VerifyOrQuit(router1.Get<Mle::Mle>().IsRouter());
        VerifyOrQuit(router2.Get<Mle::Mle>().IsRouter());

        med.Join(leader, Node::kAsMed);
        sed.Join(leader, Node::kAsSed);
        nexus.AdvanceTime(kAttachAsChildTime);
        VerifyOrQuit(med.Get<Mle::Mle>().IsChild());
        VerifyOrQuit(sed.Get<Mle::Mle>().IsChild());

        SuccessOrQuit(sed.Get<DataPollSender>().SetExternalPollPeriod(200));

        nexus.SendAndVerifyEchoRequest(router1, router2.Get<Mle::Mle>().GetMeshLocalEid(), 20, 64, 2000);
        nexus.SendAndVerifyEchoRequest(med, leader.Get<Mle::Mle>().GetMeshLocalEid(), 20, 64, 2000);
        nexus.SendAndVerifyEchoRequest(leader, sed.Get<Mle::Mle>().GetMeshLocalEid(), 20, 64, 2000);
        nexus.SendAndVerifyEchoRequest(sed, router1.Get<Mle::Mle>().GetMeshLocalEid(), 20, 64, 2000);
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
    ot::Nexus::TestRadioEndpoint();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    ot::Nexus::TestLinkEnergyScanEndToEnd();
    ot::Nexus::TestLiveNetworkWithPresets();
    ot::Nexus::TestTimedTxAirTimeAndAck();
    ot::Nexus::TestTimedTxCcaAndCollisions();
    ot::Nexus::TestLiveEnergyScanWithTimedTx();
    ot::Nexus::TestTimedScheduledTxAndCsl();
    ot::Nexus::TestTimedTxLifecycleAndPresetSwitch();
    ot::Nexus::TestTimedMeshConvergence();
#endif
    printf("All tests passed\n");
    return 0;
}
