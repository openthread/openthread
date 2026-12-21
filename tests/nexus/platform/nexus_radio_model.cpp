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

#include "nexus_radio_model.hpp"

#include <cmath>
#include <utility>

#include <openthread/platform/radio.h>

#include "nexus_core.hpp"
#include "nexus_node.hpp"
#include "nexus_radio.hpp"
#include "nexus_rf_ber.hpp"
#include "common/code_utils.hpp"
#include "common/num_utils.hpp"

namespace ot {
namespace Nexus {

RadioEndpoint::RadioEndpoint(void)
{
    for (int8_t &noise : mNoiseRssi)
    {
        noise = OT_RADIO_RSSI_INVALID;
    }
}

int8_t RadioEndpoint::GetNoiseRssi(uint8_t aChannel) const
{
    return ot::Radio::IsChannelValid(aChannel) ? mNoiseRssi[aChannel - ot::Radio::kChannelMin]
                                               : ot::Radio::kInvalidRssi;
}

RadioEndpoint RadioEndpoint::FromNode(const Node &aNode)
{
    RadioEndpoint endpoint;

    endpoint.mId         = aNode.GetId();
    endpoint.mX          = aNode.GetPositionX();
    endpoint.mY          = aNode.GetPositionY();
    endpoint.mZ          = aNode.GetPositionZ();
    endpoint.mRadioRange = aNode.GetRadioRange();
    endpoint.mTxPower    = aNode.mRadio.mTxPower;
    endpoint.mPowered    = aNode.IsPowered();
    endpoint.mChannel    = aNode.mRadio.mChannel;

    for (uint8_t channel = ot::Radio::kChannelMin; channel <= ot::Radio::kChannelMax; channel++)
    {
        endpoint.mNoiseRssi[channel - ot::Radio::kChannelMin] = aNode.mRadio.GetNoiseRssi(channel);
    }

    return endpoint;
}

static double RoundParam2(double aValue) { return std::round(aValue * 100.0) / 100.0; }

double ComputeIndoorRssiItu(double aDistUnits, double aTxPowerDbm, const RadioModel::Params &aParams)
{
    double rssi = RadioModel::kRssiMinusInfinityDbm;
    double distMeters;
    double pathloss = 0.0;
    double computedRssi;

    VerifyOrExit(std::isfinite(aDistUnits) && (aDistUnits >= 0.0) && std::isfinite(aTxPowerDbm) &&
                 std::isfinite(aParams.mMeterPerUnit) && (aParams.mMeterPerUnit >= 0.0) &&
                 std::isfinite(aParams.mExponentDb) && std::isfinite(aParams.mFixedLossDb));

    distMeters = aDistUnits * aParams.mMeterPerUnit;
    VerifyOrExit(std::isfinite(distMeters));

    if (distMeters >= 0.01)
    {
        pathloss = (aParams.mExponentDb * std::log10(distMeters)) + aParams.mFixedLossDb;
        VerifyOrExit(std::isfinite(pathloss));
        pathloss = Max(pathloss, 0.0);
    }

    computedRssi = aTxPowerDbm - pathloss;
    VerifyOrExit(std::isfinite(computedRssi));
    rssi = computedRssi;

exit:
    return rssi;
}

double ComputeIndoorRssi3gpp(double aDistUnits, double aTxPowerDbm, const RadioModel::Params &aParams)
{
    double rssi = RadioModel::kRssiMinusInfinityDbm;
    double distMeters;
    double pathloss = 0.0;
    double computedRssi;

    VerifyOrExit(std::isfinite(aDistUnits) && (aDistUnits >= 0.0) && std::isfinite(aTxPowerDbm) &&
                 std::isfinite(aParams.mMeterPerUnit) && (aParams.mMeterPerUnit >= 0.0) &&
                 std::isfinite(aParams.mExponentDb) && std::isfinite(aParams.mFixedLossDb) &&
                 std::isfinite(aParams.mNlosExponentDb) && std::isfinite(aParams.mNlosFixedLossDb));

    distMeters = aDistUnits * aParams.mMeterPerUnit;
    VerifyOrExit(std::isfinite(distMeters));

    if (distMeters >= 0.01)
    {
        pathloss = (aParams.mExponentDb * std::log10(distMeters)) + aParams.mFixedLossDb;
        VerifyOrExit(std::isfinite(pathloss));
        pathloss = Max(pathloss, 0.0);

        if (aParams.mNlosExponentDb > 0.0)
        {
            double pathlossNlos = (aParams.mNlosExponentDb * std::log10(distMeters)) + aParams.mNlosFixedLossDb;

            VerifyOrExit(std::isfinite(pathlossNlos));
            pathloss = Max(pathloss, pathlossNlos);
        }
    }

    computedRssi = aTxPowerDbm - pathloss;
    VerifyOrExit(std::isfinite(computedRssi));
    rssi = computedRssi;

exit:
    return rssi;
}

RadioModel::Params RadioModel::Params::FromPreset(Preset aPreset)
{
    Params params;

    params.mPreset = aPreset;

    switch (aPreset)
    {
    case kInstantDefault:
        params.mMeterPerUnit         = 1.0;
        params.mIsDiscLimit          = false;
        params.mUse3gppPathloss      = false;
        params.mEnableInterference   = false;
        params.mRssiMinDbm           = kRssiMinDbm;
        params.mRssiMaxDbm           = kRssiMaxDbm;
        params.mExponentDb           = kPathLossExponent;
        params.mFixedLossDb          = kPathLossConstant;
        params.mNlosExponentDb       = 0.0;
        params.mNlosFixedLossDb      = 0.0;
        params.mNoiseFloorDbm        = kRssiMinusInfinityDbm;
        params.mSnrMinThresholdDb    = 0.0;
        params.mShadowFadingSigmaDb  = 0.0;
        params.mTimeFadingSigmaMaxDb = 0.0;
        params.mMeanTimeFadingChange = 0.0;
        break;

    case kIdeal:
        params.mMeterPerUnit         = kDefaultMeterPerUnit;
        params.mIsDiscLimit          = true;
        params.mUse3gppPathloss      = false;
        params.mEnableInterference   = false;
        params.mRssiMinDbm           = -60.0;
        params.mRssiMaxDbm           = -60.0;
        params.mExponentDb           = 0.0;
        params.mFixedLossDb          = 0.0;
        params.mNlosExponentDb       = 0.0;
        params.mNlosFixedLossDb      = 0.0;
        params.mNoiseFloorDbm        = kRssiMinusInfinityDbm;
        params.mSnrMinThresholdDb    = 0.0;
        params.mShadowFadingSigmaDb  = 0.0;
        params.mTimeFadingSigmaMaxDb = 0.0;
        params.mMeanTimeFadingChange = 0.0;
        break;

    case kIdealRssi:
        params.mMeterPerUnit         = kDefaultMeterPerUnit;
        params.mIsDiscLimit          = true;
        params.mUse3gppPathloss      = false;
        params.mEnableInterference   = false;
        params.mRssiMinDbm           = kRssiMinDbm;
        params.mRssiMaxDbm           = kRssiMaxDbm;
        params.mExponentDb           = 30.0;
        params.mFixedLossDb          = RoundParam2((20.0 * std::log10(2400.0)) - 28.0);
        params.mNlosExponentDb       = 0.0;
        params.mNlosFixedLossDb      = 0.0;
        params.mNoiseFloorDbm        = kRssiMinusInfinityDbm;
        params.mSnrMinThresholdDb    = 0.0;
        params.mShadowFadingSigmaDb  = 0.0;
        params.mTimeFadingSigmaMaxDb = 0.0;
        params.mMeanTimeFadingChange = 0.0;
        break;

    case kMutualInterference:
    case kMidisc:
        params.mMeterPerUnit         = kDefaultMeterPerUnit;
        params.mIsDiscLimit          = (aPreset == kMidisc);
        params.mUse3gppPathloss      = true;
        params.mEnableInterference   = true;
        params.mRssiMinDbm           = kRssiMinDbm;
        params.mRssiMaxDbm           = kRssiMaxDbm;
        params.mExponentDb           = 17.3;
        params.mFixedLossDb          = RoundParam2(32.4 + (20.0 * std::log10(2.4)));
        params.mNlosExponentDb       = 38.3;
        params.mNlosFixedLossDb      = RoundParam2(17.3 + (24.9 * std::log10(2.4)));
        params.mNoiseFloorDbm        = kDefaultNoiseFloorDbm;
        params.mSnrMinThresholdDb    = -4.0;
        params.mShadowFadingSigmaDb  = 8.03;
        params.mTimeFadingSigmaMaxDb = 4.0;
        params.mMeanTimeFadingChange = 150.0;
        break;

    case kOutdoor:
        params.mMeterPerUnit         = 0.5;
        params.mIsDiscLimit          = false;
        params.mUse3gppPathloss      = true;
        params.mEnableInterference   = true;
        params.mRssiMinDbm           = kRssiMinDbm;
        params.mRssiMaxDbm           = kRssiMaxDbm;
        params.mExponentDb           = 17.3;
        params.mFixedLossDb          = RoundParam2(32.4 + (20.0 * std::log10(2.4)));
        params.mNlosExponentDb       = 0.0;
        params.mNlosFixedLossDb      = 0.0;
        params.mNoiseFloorDbm        = kDefaultNoiseFloorDbm;
        params.mSnrMinThresholdDb    = -4.0;
        params.mShadowFadingSigmaDb  = 3.0;
        params.mTimeFadingSigmaMaxDb = 1.0;
        params.mMeanTimeFadingChange = 150.0;
        break;
    }

    return params;
}

RadioModel::RadioModel(Preset aPreset, uint64_t aSeed)
    : mParams(Params::FromPreset(aPreset))
    , mRng(aSeed)
    , mFading(aSeed)
{
}

void RadioModel::SetPreset(Preset aPreset) { SetParams(Params::FromPreset(aPreset)); }

void RadioModel::SetParams(const Params &aParams)
{
    bool invalidateFading = (mParams.mShadowFadingSigmaDb != aParams.mShadowFadingSigmaDb) ||
                            (mParams.mTimeFadingSigmaMaxDb != aParams.mTimeFadingSigmaMaxDb) ||
                            (mParams.mMeterPerUnit != aParams.mMeterPerUnit) ||
                            (mParams.mMeanTimeFadingChange != aParams.mMeanTimeFadingChange);
    bool wasInterferenceEnabled = IsInterferenceEnabled();

    mParams = aParams;

    if (invalidateFading)
    {
        mFading.ClearCache();
    }

    if (wasInterferenceEnabled != IsInterferenceEnabled())
    {
        mActiveTx.clear();
        mActiveTxByCh.clear();
        mActiveScans.clear();
        mActiveScanByCh.clear();
    }
}

void RadioModel::Reset(uint64_t aSeed)
{
    mActiveTx.clear();
    mActiveTxByCh.clear();
    mActiveScans.clear();
    mActiveScanByCh.clear();
    mRng.Seed(aSeed);
    mFading.Reset(aSeed);
}

void RadioModel::AdvanceTime(uint64_t aNowUs) { mFading.AdvanceTime(aNowUs); }

double RadioModel::ComputeDistance(const RadioEndpoint &aTx, const RadioEndpoint &aRx)
{
    double dx = static_cast<double>(aTx.mX) - static_cast<double>(aRx.mX);
    double dy = static_cast<double>(aTx.mY) - static_cast<double>(aRx.mY);
    double dz = static_cast<double>(aTx.mZ) - static_cast<double>(aRx.mZ);

    return std::hypot(dx, dy, dz);
}

double RadioModel::GetNoiseFloorDbm(const RadioEndpoint &aRx, uint8_t aChannel) const
{
    // Noise set on the node's own radio adds to the ambient floor, so it can only raise the floor. The receive range
    // computed from the ambient floor alone (`GetMaxSearchRadius()`) therefore stays an upper bound.

    double floorDbm  = mParams.mNoiseFloorDbm;
    int8_t nodeNoise = aRx.GetNoiseRssi(aChannel);

    if (nodeNoise != OT_RADIO_RSSI_INVALID)
    {
        floorDbm = std::isfinite(floorDbm) ? AddSignalPowersDbm(nodeNoise, floorDbm) : nodeNoise;
    }

    return floorDbm;
}

bool RadioModel::ComputeRxThresholdDbm(double aNoiseFloorDbm, double &aOutFloorDbm) const
{
    bool   valid = false;
    double noiseThreshold;

    VerifyOrExit(std::isfinite(aNoiseFloorDbm) && std::isfinite(mParams.mSnrMinThresholdDb));

    noiseThreshold = aNoiseFloorDbm + mParams.mSnrMinThresholdDb;
    VerifyOrExit(std::isfinite(noiseThreshold));

    aOutFloorDbm = Max(static_cast<double>(Radio::kRadioSensitivity), noiseThreshold);
    valid        = true;

exit:
    return valid;
}

bool RadioModel::ComputeRawRssi(const RadioEndpoint &aTx,
                                const RadioEndpoint &aRx,
                                int8_t               aTxPowerDbm,
                                double              &aOutRssi)
{
    bool   inRange = false;
    double dist    = ComputeDistance(aTx, aRx);
    double rssi    = mParams.mRssiMaxDbm;

    VerifyOrExit(std::isfinite(dist));
    VerifyOrExit(std::isfinite(mParams.mRssiMinDbm) && std::isfinite(mParams.mRssiMaxDbm) &&
                 (mParams.mRssiMinDbm <= mParams.mRssiMaxDbm));

    if (mParams.mIsDiscLimit)
    {
        double radioRange = static_cast<double>(aTx.mRadioRange);

        if (std::isfinite(radioRange) && (radioRange > 0.0))
        {
            VerifyOrExit(dist <= radioRange);
        }
    }

    if (mParams.mRssiMinDbm < mParams.mRssiMaxDbm)
    {
        double txPowerDbm = static_cast<double>(aTxPowerDbm);
        double distMeters;

        VerifyOrExit(std::isfinite(mParams.mMeterPerUnit) && (mParams.mMeterPerUnit >= 0.0) &&
                     std::isfinite(mParams.mExponentDb) && std::isfinite(mParams.mFixedLossDb));

        distMeters = dist * mParams.mMeterPerUnit;
        VerifyOrExit(std::isfinite(distMeters));

        if (mParams.mUse3gppPathloss)
        {
            VerifyOrExit(std::isfinite(mParams.mNlosExponentDb) && std::isfinite(mParams.mNlosFixedLossDb));
            rssi = ComputeIndoorRssi3gpp(dist, txPowerDbm, mParams);
        }
        else
        {
            rssi = ComputeIndoorRssiItu(dist, txPowerDbm, mParams);
        }

        if ((mParams.mShadowFadingSigmaDb > 0.0) || (mParams.mTimeFadingSigmaMaxDb > 0.0))
        {
            Position srcPos{static_cast<double>(aTx.mX), static_cast<double>(aTx.mY), static_cast<double>(aTx.mZ)};
            Position dstPos{static_cast<double>(aRx.mX), static_cast<double>(aRx.mY), static_cast<double>(aRx.mZ)};

            rssi -= mFading.ComputeFadingDb(srcPos, dstPos, mParams.GetFadingParams());
        }

        VerifyOrExit(std::isfinite(rssi));
        rssi = Clamp(rssi, mParams.mRssiMinDbm, mParams.mRssiMaxDbm);
    }

    VerifyOrExit(std::isfinite(rssi));
    aOutRssi = rssi;
    inRange  = true;

exit:
    return inRange;
}

int8_t RadioModel::GetActiveTxPower(const RadioEndpoint &aTx) const
{
    auto it = mActiveTx.find(aTx.mId);

    return (it != mActiveTx.end()) ? it->second.mTxPowerDbm : aTx.mTxPower;
}

void RadioModel::EraseFromChannelSet(std::map<uint8_t, std::set<uint32_t>> &aByCh, uint8_t aChannel, uint32_t aNodeId)
{
    auto chIt = aByCh.find(aChannel);

    VerifyOrExit(chIt != aByCh.end());

    chIt->second.erase(aNodeId);

    if (chIt->second.empty())
    {
        aByCh.erase(chIt);
    }

exit:
    return;
}

int16_t RadioModel::ComputeRssi(const Node &aTxNode, const Node &aRxNode)
{
    return ComputeRssi(RadioEndpoint::FromNode(aTxNode), RadioEndpoint::FromNode(aRxNode));
}

int16_t RadioModel::ComputeRssi(const RadioEndpoint &aTx, const RadioEndpoint &aRx)
{
    int16_t rssi = kRssiOutOfRange;
    double  rawRssi;

    if (mParams.mPreset == kInstantDefault)
    {
        rssi = CalculateRssi(aTx, aRx);
        ExitNow();
    }

    VerifyOrExit(ComputeRawRssi(aTx, aRx, aTx.mTxPower, rawRssi));
    rssi = static_cast<int16_t>(ClipRssiToInt8(rawRssi));

exit:
    return rssi;
}

bool RadioModel::ShouldDropPacket(const Node &aTxNode, const Node &aRxNode, int16_t aRssi) const
{
    return ShouldDropPacket(RadioEndpoint::FromNode(aTxNode), RadioEndpoint::FromNode(aRxNode), aRssi);
}

bool RadioModel::ShouldDropPacket(const RadioEndpoint &aTx, const RadioEndpoint &aRx, int16_t aRssi) const
{
    bool   drop = true;
    double floorDbm;

    if (mParams.mPreset == kInstantDefault)
    {
        drop = ShouldDropPacket(aRssi);
        ExitNow();
    }

    VerifyOrExit(aRssi != kRssiOutOfRange);

    {
        double dist = ComputeDistance(aTx, aRx);

        VerifyOrExit(std::isfinite(dist));

        if (mParams.mIsDiscLimit)
        {
            double radioRange = static_cast<double>(aTx.mRadioRange);

            if (std::isfinite(radioRange) && (radioRange > 0.0))
            {
                VerifyOrExit(dist <= radioRange);
            }

            if (!IsInterferenceEnabled())
            {
                drop = false;
                ExitNow();
            }
        }
    }

    VerifyOrExit(ComputeRxThresholdDbm(GetNoiseFloorDbm(aRx, aRx.mChannel), floorDbm));

    {
        double rssiDbm = static_cast<double>(aRssi);

        VerifyOrExit((rssiDbm >= kRssiMinDbm) && (rssiDbm <= kRssiMaxDbm) && (rssiDbm >= floorDbm));
    }

    drop = false;

exit:
    return drop;
}

double RadioModel::GetMaxSearchRadius(const Node &aTxNode) const
{
    return GetMaxSearchRadius(RadioEndpoint::FromNode(aTxNode));
}

double RadioModel::GetMaxSearchRadius(const RadioEndpoint &aTx) const
{
    static constexpr double kDistanceMargin = 1.0;

    double maxDistance = -1.0;

    if (mParams.mPreset == kInstantDefault)
    {
        maxDistance = GetMaxReachableDistance(aTx);
        ExitNow();
    }

    if (mParams.mIsDiscLimit)
    {
        double radioRange = static_cast<double>(aTx.mRadioRange);

        if (std::isfinite(radioRange) && (radioRange > 0.0))
        {
            double bounded = radioRange + kDistanceMargin;

            maxDistance = std::isfinite(bounded) ? bounded : -1.0;
            ExitNow();
        }

        if (!IsInterferenceEnabled())
        {
            ExitNow();
        }
    }

    if (std::isfinite(mParams.mRssiMinDbm) && std::isfinite(mParams.mRssiMaxDbm) &&
        (mParams.mRssiMinDbm < mParams.mRssiMaxDbm) && (mParams.mShadowFadingSigmaDb <= 0.0) &&
        (mParams.mTimeFadingSigmaMaxDb <= 0.0) && std::isfinite(mParams.mExponentDb) && (mParams.mExponentDb > 0.0) &&
        std::isfinite(mParams.mMeterPerUnit) && (mParams.mMeterPerUnit > 0.0) && std::isfinite(mParams.mFixedLossDb))
    {
        double floorDbm;

        VerifyOrExit(ComputeRxThresholdDbm(mParams.mNoiseFloorDbm, floorDbm));
        VerifyOrExit(static_cast<double>(ClipRssiToInt8(mParams.mRssiMinDbm)) < floorDbm);
        VerifyOrExit(kRssiMinDbm < floorDbm);

        {
            double minRssi     = floorDbm - 0.5;
            double maxPathloss = static_cast<double>(GetActiveTxPower(aTx)) - minRssi;
            double expMeters   = (maxPathloss - mParams.mFixedLossDb) / mParams.mExponentDb;

            if (std::isfinite(expMeters) && (expMeters < 6.0))
            {
                double distMeters = (expMeters > -2.0) ? std::pow(10.0, expMeters) : 0.01;
                double radius     = (distMeters / mParams.mMeterPerUnit) + kDistanceMargin;

                if (std::isfinite(radius))
                {
                    maxDistance = radius;
                }
            }
        }
    }

exit:
    return maxDistance;
}

double RadioModel::SampleChannelRssi(const Node &aNode, uint8_t aChannel, const Core &aCore)
{
    return SampleChannelRssi(RadioEndpoint::FromNode(aNode), aChannel, aCore);
}

double RadioModel::SampleChannelRssi(const RadioEndpoint &aEndpoint, uint8_t aChannel, const Core &aCore)
{
    double totalDbm = kRssiMinusInfinityDbm;

    VerifyOrExit(IsInterferenceEnabled());

    totalDbm = GetNoiseFloorDbm(aEndpoint, aChannel);
    totalDbm = std::isfinite(totalDbm) ? totalDbm : kRssiMinusInfinityDbm;

    {
        auto chIt = mActiveTxByCh.find(aChannel);

        if (chIt != mActiveTxByCh.end())
        {
            for (uint32_t txId : chIt->second)
            {
                RadioEndpoint txEndpoint;
                double        rssi;

                if (txId == aEndpoint.mId)
                {
                    continue;
                }

                if (!aCore.FindRadioEndpoint(txId, txEndpoint) || !txEndpoint.mPowered)
                {
                    continue;
                }

                if (ComputeRawRssi(txEndpoint, aEndpoint, GetActiveTxPower(txEndpoint), rssi) &&
                    (rssi > kRssiMinusInfinityDbm))
                {
                    totalDbm = AddSignalPowersDbm(rssi, totalDbm);
                }
            }
        }
    }

exit:
    return totalDbm;
}

bool RadioModel::IsReceivableFrameOnAir(const Node &aNode, uint8_t aChannel, const Core &aCore)
{
    return IsReceivableFrameOnAir(RadioEndpoint::FromNode(aNode), aChannel, aCore);
}

bool RadioModel::IsReceivableFrameOnAir(const RadioEndpoint &aEndpoint, uint8_t aChannel, const Core &aCore)
{
    bool onAir = false;
    auto chIt  = mActiveTxByCh.find(aChannel);

    VerifyOrExit(IsInterferenceEnabled());
    VerifyOrExit(chIt != mActiveTxByCh.end());

    for (uint32_t txId : chIt->second)
    {
        RadioEndpoint txEndpoint;
        double        rssi;

        if (txId == aEndpoint.mId)
        {
            continue;
        }

        if (!aCore.FindRadioEndpoint(txId, txEndpoint) || !txEndpoint.mPowered)
        {
            continue;
        }

        if (ComputeRawRssi(txEndpoint, aEndpoint, GetActiveTxPower(txEndpoint), rssi) &&
            !ShouldDropPacket(txEndpoint, aEndpoint, ClipRssiToInt8(rssi)))
        {
            onAir = true;
            break;
        }
    }

exit:
    return onAir;
}

void RadioModel::BeginTx(uint32_t aTxNodeId, uint8_t aChannel, int8_t aTxPowerDbm)
{
    ActiveTxInfo txInfo;

    VerifyOrExit(IsInterferenceEnabled());

    if (mActiveTx.find(aTxNodeId) != mActiveTx.end())
    {
        EndTx(aTxNodeId, aChannel);
    }

    txInfo.mChannel    = aChannel;
    txInfo.mTxPowerDbm = aTxPowerDbm;

    {
        auto &chTx = mActiveTxByCh[aChannel];

        for (uint32_t otherTxId : chTx)
        {
            auto otherIt = mActiveTx.find(otherTxId);

            if ((otherTxId == aTxNodeId) || (otherIt == mActiveTx.end()))
            {
                continue;
            }

            txInfo.mInterferers[otherTxId] = otherIt->second.mTxPowerDbm;

            {
                auto existingIt = otherIt->second.mInterferers.find(aTxNodeId);

                if (existingIt == otherIt->second.mInterferers.end())
                {
                    otherIt->second.mInterferers[aTxNodeId] = aTxPowerDbm;
                }
                else
                {
                    existingIt->second = Max(existingIt->second, aTxPowerDbm);
                }
            }
        }

        chTx.insert(aTxNodeId);
    }

    mActiveTx[aTxNodeId] = std::move(txInfo);

exit:
    return;
}

void RadioModel::EndTx(uint32_t aTxNodeId, uint8_t aChannel)
{
    auto txIt = mActiveTx.find(aTxNodeId);

    if (txIt != mActiveTx.end())
    {
        EraseFromChannelSet(mActiveTxByCh, txIt->second.mChannel, aTxNodeId);
        mActiveTx.erase(txIt);
    }

    EraseFromChannelSet(mActiveTxByCh, aChannel, aTxNodeId);
}

bool RadioModel::EvaluateRxSuccess(const Node &aTxNode,
                                   const Node &aRxNode,
                                   uint8_t     aChannel,
                                   size_t      aPsduLenBytes,
                                   int16_t    &aOutRssi,
                                   const Core &aCore,
                                   bool       *aOutFcsError)
{
    return EvaluateRxSuccess(RadioEndpoint::FromNode(aTxNode), RadioEndpoint::FromNode(aRxNode), aChannel,
                             aPsduLenBytes, aOutRssi, aCore, aOutFcsError);
}

bool RadioModel::EvaluateRxSuccess(const RadioEndpoint &aTx,
                                   const RadioEndpoint &aRx,
                                   uint8_t              aChannel,
                                   size_t               aPsduLenBytes,
                                   int16_t             &aOutRssi,
                                   const Core          &aCore,
                                   bool                *aOutFcsError)
{
    bool   success = false;
    auto   txIt    = mActiveTx.find(aTx.mId);
    int8_t txPowerDbm;
    double rawRssi;
    double powIntfMax;
    double sirDb;

    aOutRssi = kRssiOutOfRange;

    if (aOutFcsError != nullptr)
    {
        *aOutFcsError = false;
    }

    VerifyOrExit(aTx.mId != aRx.mId);

    if (mParams.mPreset == kInstantDefault)
    {
        aOutRssi = CalculateRssi(aTx, aRx);
        success  = !ShouldDropPacket(aOutRssi);
        ExitNow();
    }

    txPowerDbm =
        ((txIt != mActiveTx.end()) && (txIt->second.mChannel == aChannel)) ? txIt->second.mTxPowerDbm : aTx.mTxPower;

    VerifyOrExit(ComputeRawRssi(aTx, aRx, txPowerDbm, rawRssi));

    aOutRssi = static_cast<int16_t>(ClipRssiToInt8(rawRssi));
    VerifyOrExit(!ShouldDropPacket(aTx, aRx, aOutRssi));

    if (!IsInterferenceEnabled())
    {
        success = true;
        ExitNow();
    }

    VerifyOrExit(mActiveTx.find(aRx.mId) == mActiveTx.end());

    powIntfMax = GetNoiseFloorDbm(aRx, aChannel);
    powIntfMax = std::isfinite(powIntfMax) ? powIntfMax : kRssiMinusInfinityDbm;

    if ((txIt != mActiveTx.end()) && (txIt->second.mChannel == aChannel))
    {
        for (const auto &entry : txIt->second.mInterferers)
        {
            uint32_t      intfId = entry.first;
            RadioEndpoint intfEndpoint;
            double        powIntf;

            VerifyOrExit(intfId != aRx.mId);

            if (!aCore.FindRadioEndpoint(intfId, intfEndpoint))
            {
                continue;
            }

            if (ComputeRawRssi(intfEndpoint, aRx, entry.second, powIntf) && (powIntf > kRssiMinusInfinityDbm))
            {
                powIntfMax = AddSignalPowersDbm(powIntf, powIntfMax);
            }
        }
    }
    else
    {
        auto chIt = mActiveTxByCh.find(aChannel);

        if (chIt != mActiveTxByCh.end())
        {
            for (uint32_t intfId : chIt->second)
            {
                RadioEndpoint intfEndpoint;
                double        powIntf;

                if (intfId == aTx.mId)
                {
                    continue;
                }

                VerifyOrExit(intfId != aRx.mId);

                if (!aCore.FindRadioEndpoint(intfId, intfEndpoint) || !intfEndpoint.mPowered)
                {
                    continue;
                }

                if (ComputeRawRssi(intfEndpoint, aRx, GetActiveTxPower(intfEndpoint), powIntf) &&
                    (powIntf > kRssiMinusInfinityDbm))
                {
                    powIntfMax = AddSignalPowersDbm(powIntf, powIntfMax);
                }
            }
        }
    }

    sirDb   = rawRssi - powIntfMax;
    success = BerModel::EvaluateFrameSuccess(sirDb, aPsduLenBytes, mRng);

    if (!success && (aOutFcsError != nullptr))
    {
        *aOutFcsError = true;
    }

exit:
    return success;
}

bool RadioModel::BeginEnergyScan(uint32_t aNodeId, uint8_t aChannel, double aInitialRssiDbm)
{
    bool   started     = false;
    double initialRssi = std::isfinite(aInitialRssiDbm) ? aInitialRssiDbm : kRssiMinusInfinityDbm;

    if (!IsInterferenceEnabled())
    {
        started = true;
        ExitNow();
    }

    VerifyOrExit(mActiveTx.find(aNodeId) == mActiveTx.end());
    VerifyOrExit(mActiveScans.find(aNodeId) == mActiveScans.end());

    mActiveScans[aNodeId] = ActiveScanInfo{aChannel, initialRssi};
    mActiveScanByCh[aChannel].insert(aNodeId);
    started = true;

exit:
    return started;
}

void RadioModel::UpdateEnergyScans(uint8_t aChannel, const Core &aCore)
{
    auto chIt = mActiveScanByCh.find(aChannel);

    VerifyOrExit(IsInterferenceEnabled());
    VerifyOrExit(chIt != mActiveScanByCh.end());

    for (uint32_t scannerId : chIt->second)
    {
        RadioEndpoint scannerEndpoint;
        auto          scanIt = mActiveScans.find(scannerId);

        if (aCore.FindRadioEndpoint(scannerId, scannerEndpoint) && scannerEndpoint.mPowered &&
            (scanIt != mActiveScans.end()))
        {
            double sample = SampleChannelRssi(scannerEndpoint, aChannel, aCore);

            if (sample > scanIt->second.mMaxRssiDbm)
            {
                scanIt->second.mMaxRssiDbm = sample;
            }
        }
    }

exit:
    return;
}

int8_t RadioModel::EndEnergyScan(uint32_t aNodeId, uint8_t aChannel)
{
    int8_t result = OT_RADIO_RSSI_INVALID;
    auto   scanIt = mActiveScans.find(aNodeId);

    if (!IsInterferenceEnabled())
    {
        if (scanIt != mActiveScans.end())
        {
            EraseFromChannelSet(mActiveScanByCh, scanIt->second.mChannel, aNodeId);
            mActiveScans.erase(scanIt);
        }

        EraseFromChannelSet(mActiveScanByCh, aChannel, aNodeId);
        result = ClipRssiToInt8(kRssiMinusInfinityDbm);
        ExitNow();
    }

    VerifyOrExit(scanIt != mActiveScans.end());

    result = ClipRssiToInt8(scanIt->second.mMaxRssiDbm);
    EraseFromChannelSet(mActiveScanByCh, scanIt->second.mChannel, aNodeId);
    EraseFromChannelSet(mActiveScanByCh, aChannel, aNodeId);
    mActiveScans.erase(scanIt);

exit:
    return result;
}

int16_t RadioModel::CalculateRssi(const Node &aTxNode, const Node &aRxNode)
{
    return CalculateRssi(RadioEndpoint::FromNode(aTxNode), RadioEndpoint::FromNode(aRxNode));
}

int16_t RadioModel::CalculateRssi(const RadioEndpoint &aTx, const RadioEndpoint &aRx)
{
    // Simple path loss model:
    // RSSI = TxPower - PathLoss
    // PathLoss = kPathLossExponent * log10(distance) + kPathLossConstant

    int16_t rssi        = kRssiOutOfRange;
    double  rawDistance = ComputeDistance(aTx, aRx);
    double  radioRange  = static_cast<double>(aTx.mRadioRange);
    double  distance;
    double  rssiDbm;

    VerifyOrExit(std::isfinite(rawDistance));

    if (std::isfinite(radioRange) && (radioRange > 0.0))
    {
        VerifyOrExit(rawDistance <= radioRange);
    }

    distance = Max(rawDistance, 1.0);
    rssiDbm  = aTx.mTxPower - (kPathLossConstant + (kPathLossExponent * std::log10(distance)));

    VerifyOrExit(std::isfinite(rssiDbm));
    rssi = static_cast<int16_t>(std::round(rssiDbm));

exit:
    return rssi;
}

bool RadioModel::ShouldDropPacket(int16_t aRssi) { return aRssi < Radio::kRadioSensitivity; }

double RadioModel::GetMaxReachableDistance(const Node &aTxNode)
{
    return GetMaxReachableDistance(RadioEndpoint::FromNode(aTxNode));
}

double RadioModel::GetMaxReachableDistance(const RadioEndpoint &aTx)
{
    static constexpr double kDistanceMargin = 1.0;

    double maxDistance = -1.0;
    double radioRange  = static_cast<double>(aTx.mRadioRange);

    if (kPathLossExponent > 0.0)
    {
        // Account for `std::round()` in `CalculateRssi()`: values above `kRadioSensitivity - 0.5` round up.
        double exponent = (static_cast<double>(aTx.mTxPower) - (static_cast<double>(Radio::kRadioSensitivity) - 0.5) -
                           kPathLossConstant) /
                          kPathLossExponent;
        double pathLossDistance = std::pow(10.0, exponent);

        if (std::isfinite(pathLossDistance))
        {
            maxDistance = pathLossDistance;
        }
    }

    if (std::isfinite(radioRange) && (radioRange > 0.0))
    {
        maxDistance = (maxDistance < 0.0) ? radioRange : Min(maxDistance, radioRange);
    }

    if (maxDistance >= 0.0)
    {
        maxDistance += kDistanceMargin;

        if (!std::isfinite(maxDistance))
        {
            maxDistance = -1.0;
        }
    }

    return maxDistance;
}

} // namespace Nexus
} // namespace ot
