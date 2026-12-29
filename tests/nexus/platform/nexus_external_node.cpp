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

#include "nexus_external_node.hpp"

#include <algorithm>
#include <cmath>
#include <string.h>
#include <utility>
#include <vector>

#include "nexus_core.hpp"
#include "nexus_node.hpp"
#include "common/code_utils.hpp"
#include "common/num_utils.hpp"
#include "common/numeric_limits.hpp"

namespace ot {
namespace Nexus {

static void ClearExternalTxAckTarget(ExternalNode::TxState &aTx)
{
    aTx.mAckNodeId           = kInvalidNodeId;
    aTx.mAckIsExternal       = false;
    aTx.mAckNodeResetCount   = 0;
    aTx.mAckNodeDisableCount = 0;
    aTx.mAckExtInstanceToken = 0;
    aTx.mAckExtPowerOffCount = 0;
}

ExternalNode::TxState::TxState(void) { Reset(); }

void ExternalNode::TxState::Reset(void)
{
    mPhase           = kTxIdle;
    mChannel         = 0;
    mTxPower         = 0;
    mCcaThreshold    = Radio::kDefaultCcaEnergyDetectThreshold;
    mCsmaCaEnabled   = false;
    mAckRequested    = false;
    mAckFramePending = false;
    mAckRxRssi       = OT_RADIO_RSSI_INVALID;
    mToken           = 0;
    mTxSfdTimeUs     = 0;
    mTxEndTimeUs     = 0;
    mAckSfdTimeUs    = 0;
    mEventId         = Scheduler::kInvalidEventId;
    ClearExternalTxAckTarget(*this);
    mTxFrame.Reset();
    mAckFrame.Reset();
}

ExternalNode::ExternalNode(uint32_t                     aId,
                           uint64_t                     aInstanceToken,
                           const ExternalNodeConfig    &aConfig,
                           const ExternalNodeCallbacks &aCallbacks)
    : mId(aId)
    , mInstanceToken(aInstanceToken)
    , mX(aConfig.mX)
    , mY(aConfig.mY)
    , mZ(aConfig.mZ)
    , mChannel(aConfig.mChannel)
    , mTxPower(aConfig.mTxPower)
    , mRxOn(aConfig.mRxOn)
    , mPowered(aConfig.mPowered)
    , mInfraIfEnabled(aConfig.mInfraIfEnabled)
    , mCallbacks(aCallbacks)
{
    SetRadioRange(aConfig.mRadioRange);
}

void ExternalNode::SetPosition(float aX, float aY, float aZ)
{
    mX = aX;
    mY = aY;
    mZ = aZ;
}

void ExternalNode::SetRadioRange(float aRadioRange)
{
    mRadioRange = (std::isfinite(aRadioRange) && (aRadioRange > 0.0f)) ? aRadioRange : 0.0f;
}

RadioEndpoint ExternalNode::ToRadioEndpoint(void) const
{
    RadioEndpoint endpoint;

    endpoint.mId         = mId;
    endpoint.mX          = mX;
    endpoint.mY          = mY;
    endpoint.mZ          = mZ;
    endpoint.mRadioRange = mRadioRange;
    endpoint.mTxPower    = mTxPower;
    endpoint.mPowered    = mPowered;

    return endpoint;
}

bool ExternalNode::CanReceiveOnChannel(uint8_t aChannel) const
{
    return mPowered && mRxOn && (mChannel == aChannel) && !mEnergyScanning;
}

bool ExternalNode::CanReceiveTimedOnChannel(uint8_t aChannel) const
{
    return CanReceiveOnChannel(aChannel) && !IsTxActive() && !IsAckTxBusy();
}

//---------------------------------------------------------------------------------------------------------------------
// Core external node management

ExternalNode *Core::FindExternalNodeById(uint32_t aNodeId)
{
    auto it = mExternalNodes.find(aNodeId);

    return (it != mExternalNodes.end()) ? it->second.get() : nullptr;
}

const ExternalNode *Core::FindExternalNodeById(uint32_t aNodeId) const
{
    auto it = mExternalNodes.find(aNodeId);

    return (it != mExternalNodes.end()) ? it->second.get() : nullptr;
}

void Core::ReleaseAck(uint32_t aAckNodeId,
                      bool     aAckIsExternal,
                      bool     aOnAir,
                      uint64_t aExtInstanceToken,
                      uint64_t aExtPowerOffCount)
{
    if (aAckIsExternal)
    {
        ExternalNode *ackExt = FindExternalNodeById(aAckNodeId);

        VerifyOrExit((ackExt != nullptr) && (ackExt->mInstanceToken == aExtInstanceToken) &&
                     (ackExt->mPowerOffCount == aExtPowerOffCount));

        if (aOnAir)
        {
            VerifyOrQuit(ackExt->mAckOnAirCount > 0);
            ackExt->mAckOnAirCount--;
        }
        else
        {
            VerifyOrQuit(ackExt->mPendingAckCount > 0);
            ackExt->mPendingAckCount--;
        }
    }
    else
    {
        Node *ackNode = FindNodeById(aAckNodeId);

        VerifyOrExit(ackNode != nullptr);

        if (aOnAir)
        {
            VerifyOrQuit(ackNode->mRadio.mAckOnAirCount > 0);
            ackNode->mRadio.mAckOnAirCount--;
        }
        else
        {
            VerifyOrQuit(ackNode->mRadio.mPendingAckCount > 0);
            ackNode->mRadio.mPendingAckCount--;
        }

        if (!ackNode->mRadio.IsAckTxBusy())
        {
            ackNode->mRadio.mAckSelfNodeId = kInvalidNodeId;
        }
    }

exit:
    return;
}

bool Core::IsExternalTxContextValid(uint32_t aTxNodeId, uint64_t aTxToken, ExternalNode::TxPhase aPhase) const
{
    const ExternalNode *extTx = FindExternalNodeById(aTxNodeId);

    return (extTx != nullptr) && extTx->mPowered && (extTx->mTx.mToken == aTxToken) && (extTx->mTx.mPhase == aPhase);
}

void Core::RegisterExternalNodeInternal(uint32_t                     aNodeId,
                                        const ExternalNodeConfig    &aConfig,
                                        const ExternalNodeCallbacks &aCallbacks)
{
    std::unique_ptr<ExternalNode> extNode(new ExternalNode(aNodeId, mNextExternalInstanceToken++, aConfig, aCallbacks));

    mExternalNodes.emplace(aNodeId, std::move(extNode));
    mSpatialIndex.Upsert(aNodeId, Position{static_cast<double>(aConfig.mX), static_cast<double>(aConfig.mY),
                                           static_cast<double>(aConfig.mZ)});
}

Error Core::RegisterExternalNode(const ExternalNodeConfig    &aConfig,
                                 const ExternalNodeCallbacks &aCallbacks,
                                 uint32_t                    &aOutNodeId)
{
    Error    error = kErrorNone;
    uint32_t id;

    aOutNodeId = kInvalidNodeId;

    VerifyOrExit(ot::Radio::IsChannelValid(aConfig.mChannel), error = kErrorInvalidArgs);
    SuccessOrExit(error = AllocateNodeId(id));

    RegisterExternalNodeInternal(id, aConfig, aCallbacks);
    aOutNodeId = id;

exit:
    return error;
}

Error Core::RegisterExternalNodeWithId(uint32_t                     aNodeId,
                                       const ExternalNodeConfig    &aConfig,
                                       const ExternalNodeCallbacks &aCallbacks)
{
    Error error = kErrorNone;

    VerifyOrExit(IsValidNodeId(aNodeId), error = kErrorInvalidArgs);
    VerifyOrExit(ot::Radio::IsChannelValid(aConfig.mChannel), error = kErrorInvalidArgs);
    VerifyOrExit(!HasNodeId(aNodeId), error = kErrorAlready);

    if (aNodeId >= mCurNodeId)
    {
        mCurNodeId = NextValidNodeId(aNodeId);
    }

    RegisterExternalNodeInternal(aNodeId, aConfig, aCallbacks);

exit:
    return error;
}

Error Core::UnregisterExternalNode(uint32_t aNodeId)
{
    Error                         error = kErrorNone;
    auto                          it    = mExternalNodes.find(aNodeId);
    std::unique_ptr<ExternalNode> removed;

    VerifyOrExit(it != mExternalNodes.end(), error = kErrorNotFound);

    removed = std::move(it->second);
    mExternalNodes.erase(it);

    removed->mPowered = false;
    removed->mPowerOffCount++;
    CancelExternalNodeActivity(*removed);
    mSpatialIndex.Remove(aNodeId);
    mInfraIfLinkModel.RemoveNode(aNodeId);

    removed.reset();

    for (Observer &observer : mObservers)
    {
        observer.OnNodeRemoved(aNodeId);
    }

exit:
    return error;
}

bool Core::HasExternalNode(uint32_t aNodeId) const { return FindExternalNodeById(aNodeId) != nullptr; }

Error Core::SetExternalNodePosition(uint32_t aNodeId, float aX, float aY, float aZ)
{
    Error         error   = kErrorNone;
    ExternalNode *extNode = FindExternalNodeById(aNodeId);

    VerifyOrExit(extNode != nullptr, error = kErrorNotFound);

    extNode->SetPosition(aX, aY, aZ);
    mSpatialIndex.Upsert(aNodeId, Position{static_cast<double>(aX), static_cast<double>(aY), static_cast<double>(aZ)});

exit:
    return error;
}

Error Core::SetExternalNodeRadioRange(uint32_t aNodeId, float aRange)
{
    Error         error   = kErrorNone;
    ExternalNode *extNode = FindExternalNodeById(aNodeId);

    VerifyOrExit(extNode != nullptr, error = kErrorNotFound);

    extNode->SetRadioRange(aRange);

exit:
    return error;
}

Error Core::SetExternalNodePowered(uint32_t aNodeId, bool aPowered)
{
    Error         error   = kErrorNone;
    ExternalNode *extNode = FindExternalNodeById(aNodeId);

    VerifyOrExit(extNode != nullptr, error = kErrorNotFound);
    VerifyOrExit(extNode->mPowered != aPowered);

    extNode->mPowered = aPowered;

    if (!aPowered)
    {
        extNode->mPowerOffCount++;
        CancelExternalNodeActivity(*extNode);
    }

exit:
    return error;
}

Error Core::SetExternalNodeRadioState(uint32_t aNodeId, uint8_t aChannel, int8_t aTxPower, bool aRxOn)
{
    Error         error   = kErrorNone;
    ExternalNode *extNode = FindExternalNodeById(aNodeId);
    uint8_t       prevChannel;

    VerifyOrExit(extNode != nullptr, error = kErrorNotFound);
    VerifyOrExit(ot::Radio::IsChannelValid(aChannel), error = kErrorInvalidArgs);

    prevChannel       = extNode->mChannel;
    extNode->mChannel = aChannel;
    extNode->mTxPower = aTxPower;
    extNode->mRxOn    = aRxOn;

    if (!aRxOn || (aChannel != prevChannel))
    {
        AbortPendingAcksFromExternal(*extNode);
    }

exit:
    return error;
}

Error Core::SetExternalNodeInfraIfEnabled(uint32_t aNodeId, bool aEnabled)
{
    Error         error   = kErrorNone;
    ExternalNode *extNode = FindExternalNodeById(aNodeId);

    VerifyOrExit(extNode != nullptr, error = kErrorNotFound);
    VerifyOrExit(extNode->mInfraIfEnabled != aEnabled);

    extNode->mInfraIfEnabled = aEnabled;

    if (!aEnabled)
    {
        extNode->mInfraIfDisableCount++;
        ClearExternalPendingInfraIf(*extNode);
        mImpairment.CancelInfraIfForNode(mScheduler, aNodeId);
        CancelPendingInfraIfDeliveriesForTarget(aNodeId);
        mInfraIfLinkModel.ClearNodeQueue(aNodeId);
    }

exit:
    return error;
}

Error Core::SubmitExternalRadioTx(uint32_t aNodeId, const ExternalRadioTxRequest &aRequest)
{
    Error         error   = kErrorNone;
    ExternalNode *extNode = FindExternalNodeById(aNodeId);

    VerifyOrExit(extNode != nullptr, error = kErrorNotFound);
    VerifyOrExit(extNode->mPowered, error = kErrorInvalidState);
    VerifyOrExit((aRequest.mPsdu != nullptr) && (aRequest.mLength >= 1) && (aRequest.mLength <= Radio::kMaxFrameSize) &&
                     ot::Radio::IsChannelValid(aRequest.mChannel),
                 error = kErrorInvalidArgs);
    VerifyOrExit(!extNode->IsTxActive() && !extNode->mEnergyScanning && !extNode->IsAckTxBusy(), error = kErrorBusy);

    extNode->mTx.Reset();
    extNode->mTx.mToken            = mNextExternalTxToken++;
    extNode->mTx.mChannel          = aRequest.mChannel;
    extNode->mTx.mTxPower          = aRequest.mTxPower;
    extNode->mTx.mCcaThreshold     = aRequest.mCcaThreshold;
    extNode->mTx.mCsmaCaEnabled    = aRequest.mCsmaCaEnabled;
    extNode->mTx.mAckRequested     = aRequest.mAckRequested;
    extNode->mTx.mTxFrame.mChannel = aRequest.mChannel;
    extNode->mTx.mTxFrame.mLength  = aRequest.mLength;
    memcpy(extNode->mTx.mTxFrame.mPsdu, aRequest.mPsdu, aRequest.mLength);

    if (mRadioModel.IsTimedMode())
    {
        StartExternalTimedRadioTx(*extNode);
    }
    else
    {
        extNode->mTx.mPhase   = ExternalNode::kTxPendingInstant;
        extNode->mTx.mEventId = mScheduler.ScheduleAt(mNow, HandleExternalInstantTx, extNode);
    }

exit:
    return error;
}

int8_t Core::SampleExternalNodeRssi(uint32_t aNodeId, uint8_t aChannel)
{
    int8_t        rssi    = OT_RADIO_RSSI_INVALID;
    ExternalNode *extNode = FindExternalNodeById(aNodeId);

    VerifyOrExit((extNode != nullptr) && extNode->mPowered && ot::Radio::IsChannelValid(aChannel));

    if (mRadioModel.IsTimedMode())
    {
        rssi = ClipRssiToInt8(mRadioModel.SampleChannelRssi(extNode->ToRadioEndpoint(), aChannel, *this));
    }
    else
    {
        rssi = Radio::kRadioSensitivity;
    }

exit:
    return rssi;
}

Error Core::StartExternalNodeEnergyScan(uint32_t aNodeId, uint8_t aChannel, uint16_t aDurationMs)
{
    Error         error   = kErrorNone;
    ExternalNode *extNode = FindExternalNodeById(aNodeId);
    double        initialRssi;
    uint64_t      endTime;

    VerifyOrExit(extNode != nullptr, error = kErrorNotFound);
    VerifyOrExit(extNode->mPowered, error = kErrorInvalidState);
    VerifyOrExit(ot::Radio::IsChannelValid(aChannel), error = kErrorInvalidArgs);
    VerifyOrExit(!extNode->mEnergyScanning && !extNode->IsTxActive() && !extNode->IsAckTxBusy(), error = kErrorBusy);

    initialRssi = mRadioModel.IsTimedMode() ? mRadioModel.SampleChannelRssi(extNode->ToRadioEndpoint(), aChannel, *this)
                                            : static_cast<double>(Radio::kRadioSensitivity);

    VerifyOrExit(mRadioModel.BeginEnergyScan(aNodeId, aChannel, initialRssi), error = kErrorBusy);

    extNode->mEnergyScanning    = true;
    extNode->mEnergyScanChannel = aChannel;
    endTime                     = AddSafely(mNow, static_cast<uint64_t>(aDurationMs) * 1000u);
    extNode->mEnergyScanEventId = mScheduler.ScheduleAt(endTime, HandleExternalEnergyScanDone, extNode);

exit:
    return error;
}

Error Core::SubmitExternalInfraIfPacket(uint32_t aNodeId, const uint8_t *aBytes, uint16_t aLength)
{
    Error         error   = kErrorNone;
    ExternalNode *extNode = FindExternalNodeById(aNodeId);
    Ip6::Header   header;

    VerifyOrExit(extNode != nullptr, error = kErrorNotFound);
    VerifyOrExit(extNode->mPowered && extNode->mInfraIfEnabled, error = kErrorInvalidState);
    VerifyOrExit((aBytes != nullptr) && (aLength >= sizeof(Ip6::Header)), error = kErrorInvalidArgs);

    memcpy(&header, aBytes, sizeof(header));
    VerifyOrExit(header.IsVersion6(), error = kErrorInvalidArgs);

    extNode->mPendingInfraIfTx.emplace_back(aBytes, aBytes + aLength);
    MarkExternalPendingInfraIf(*extNode);

exit:
    return error;
}

void Core::CancelExternalNodeActivity(ExternalNode &aExtNode)
{
    CancelExternalTx(aExtNode);
    CancelExternalEnergyScan(aExtNode);
    ClearExternalPendingInfraIf(aExtNode);
    AbortPendingAcksFromExternal(aExtNode);
    mImpairment.CancelForNode(mScheduler, aExtNode.mId);
    CancelPendingInfraIfDeliveriesForTarget(aExtNode.mId);
    mInfraIfLinkModel.ClearNodeQueue(aExtNode.mId);
}

void Core::CancelExternalTx(ExternalNode &aExtNode)
{
    ExternalNode::TxState &tx = aExtNode.mTx;

    VerifyOrExit(tx.IsActive());

    if (tx.mEventId != Scheduler::kInvalidEventId)
    {
        mScheduler.Cancel(tx.mEventId);
        tx.mEventId = Scheduler::kInvalidEventId;
    }

    switch (tx.mPhase)
    {
    case ExternalNode::kTxAir:
        mRadioModel.EndTx(aExtNode.mId, tx.mChannel);
        break;

    case ExternalNode::kTxAckTurnaround:
        if (tx.mAckNodeId != kInvalidNodeId)
        {
            ReleaseAck(tx.mAckNodeId, tx.mAckIsExternal, /* aOnAir */ false, tx.mAckExtInstanceToken,
                       tx.mAckExtPowerOffCount);
        }
        break;

    case ExternalNode::kTxAckAir:
        if (tx.mAckNodeId != kInvalidNodeId)
        {
            mRadioModel.EndTx(tx.mAckNodeId, tx.mChannel);
            ReleaseAck(tx.mAckNodeId, tx.mAckIsExternal, /* aOnAir */ true, tx.mAckExtInstanceToken,
                       tx.mAckExtPowerOffCount);
        }
        break;

    case ExternalNode::kTxIdle:
    case ExternalNode::kTxPendingInstant:
    case ExternalNode::kTxInstantActive:
    case ExternalNode::kTxPendingTimed:
    case ExternalNode::kTxCca:
    case ExternalNode::kTxAckWaitTimeout:
        break;
    }

    tx.Reset();

exit:
    return;
}

void Core::CancelExternalEnergyScan(ExternalNode &aExtNode)
{
    if (aExtNode.mEnergyScanEventId != Scheduler::kInvalidEventId)
    {
        mScheduler.Cancel(aExtNode.mEnergyScanEventId);
        aExtNode.mEnergyScanEventId = Scheduler::kInvalidEventId;
    }

    if (aExtNode.mEnergyScanning)
    {
        IgnoreReturnValue(mRadioModel.EndEnergyScan(aExtNode.mId, aExtNode.mEnergyScanChannel));
        aExtNode.mEnergyScanning = false;
    }

    aExtNode.mEnergyScanChannel = 0;
}

void Core::AbortPendingAcksFromExternal(ExternalNode &aAckNode)
{
    uint32_t ackNodeId     = aAckNode.mId;
    uint64_t instanceToken = aAckNode.mInstanceToken;

    VerifyOrExit(aAckNode.IsAckTxBusy());

    for (Node &txNode : mNodes)
    {
        Radio::TimedTx &timedTx = txNode.mRadio.mTimedTx;

        if (!timedTx.mAckIsExternal || (timedTx.mAckNodeId != ackNodeId) ||
            (timedTx.mAckExtInstanceToken != instanceToken))
        {
            continue;
        }

        if (timedTx.mPhase == Radio::kTimedTxAckTurnaround)
        {
            timedTx.mAckNodeId           = kInvalidNodeId;
            timedTx.mAckIsExternal       = false;
            timedTx.mAckExtInstanceToken = 0;
            timedTx.mAckExtPowerOffCount = 0;
            VerifyOrQuit(aAckNode.mPendingAckCount > 0);
            aAckNode.mPendingAckCount--;
            ScheduleTimedTxAckTimeout(txNode);
        }
        else if (timedTx.mPhase == Radio::kTimedTxAckAir)
        {
            mRadioModel.EndTx(ackNodeId, timedTx.mChannel);
            timedTx.mAckNodeId           = kInvalidNodeId;
            timedTx.mAckIsExternal       = false;
            timedTx.mAckExtInstanceToken = 0;
            timedTx.mAckExtPowerOffCount = 0;
            VerifyOrQuit(aAckNode.mAckOnAirCount > 0);
            aAckNode.mAckOnAirCount--;
            ScheduleTimedTxAckTimeout(txNode);
        }
    }

    AbortExternalPendingAcksFrom(ackNodeId, /* aAckIsExternal */ true, instanceToken, aAckNode.mPendingAckCount,
                                 aAckNode.mAckOnAirCount);

    VerifyOrQuit(!aAckNode.IsAckTxBusy());

exit:
    return;
}

void Core::AbortExternalPendingAcksFrom(uint32_t  aAckNodeId,
                                        bool      aAckIsExternal,
                                        uint64_t  aExtInstanceToken,
                                        uint16_t &aPendingAckCount,
                                        uint16_t &aAckOnAirCount)
{
    std::vector<uint32_t> extTxIds;

    for (const auto &entry : mExternalNodes)
    {
        const ExternalNode::TxState &tx = entry.second->mTx;

        if ((tx.mAckIsExternal == aAckIsExternal) && (tx.mAckNodeId == aAckNodeId) &&
            (!aAckIsExternal || (tx.mAckExtInstanceToken == aExtInstanceToken)) &&
            ((tx.mPhase == ExternalNode::kTxAckTurnaround) || (tx.mPhase == ExternalNode::kTxAckAir)))
        {
            extTxIds.push_back(entry.first);
        }
    }

    std::sort(extTxIds.begin(), extTxIds.end());

    for (uint32_t extTxId : extTxIds)
    {
        ExternalNode          *txExt = FindExternalNodeById(extTxId);
        ExternalNode::TxState *tx;

        if (txExt == nullptr)
        {
            continue;
        }

        tx = &txExt->mTx;

        if (tx->mPhase == ExternalNode::kTxAckTurnaround)
        {
            ClearExternalTxAckTarget(*tx);
            VerifyOrQuit(aPendingAckCount > 0);
            aPendingAckCount--;
            ScheduleExternalTimedTxAckTimeout(*txExt);
        }
        else if (tx->mPhase == ExternalNode::kTxAckAir)
        {
            mRadioModel.EndTx(aAckNodeId, tx->mChannel);
            ClearExternalTxAckTarget(*tx);
            VerifyOrQuit(aAckOnAirCount > 0);
            aAckOnAirCount--;
            ScheduleExternalTimedTxAckTimeout(*txExt);
        }
    }
}

bool Core::DeliverInstantToExternalNode(const InstantTxGuard &aTxGuard,
                                        const RadioEndpoint  &aTxEndpoint,
                                        uint32_t              aRxNodeId,
                                        const Radio::Frame   &aTxFrame,
                                        uint8_t               aChannel,
                                        bool                  aAckRequested,
                                        InstantAckInfo       &aAckInfo)
{
    bool          txValid = true;
    ExternalNode *extRx   = FindExternalNodeById(aRxNodeId);
    RadioEndpoint rxEndpoint;
    int16_t       localRssi;

    VerifyOrExit((extRx != nullptr) && extRx->CanReceiveOnChannel(aChannel));

    rxEndpoint = extRx->ToRadioEndpoint();
    localRssi  = mRadioModel.ComputeRssi(aTxEndpoint, rxEndpoint);

    VerifyOrExit(!mRadioModel.ShouldDropPacket(aTxEndpoint, rxEndpoint, localRssi));

    {
        Radio::Frame rxFrame(aTxFrame);
        PacketAction action;
        uint64_t     rxInstanceToken = extRx->mInstanceToken;
        uint64_t     rxPowerOffCount = extRx->mPowerOffCount;

        rxFrame.mInfo.mRxInfo.mTimestamp = mNow;
        rxFrame.mInfo.mRxInfo.mRssi      = ClampToInt8(localRssi);
        rxFrame.mInfo.mRxInfo.mLqi       = kDefaultRxLqi;

        if (mImpairment.HasRadioHook())
        {
            RadioPacketInfo      info;
            std::vector<uint8_t> psdu(rxFrame.GetPsdu(), rxFrame.GetPsdu() + rxFrame.GetLength());

            info.mTxNodeId = aTxGuard.mNodeId;
            info.mRxNodeId = aRxNodeId;
            info.mChannel  = aChannel;
            info.mRssi     = rxFrame.mInfo.mRxInfo.mRssi;
            info.mIsAck    = false;

            mImpairment.InvokeRadioHook(info, psdu, action);

            VerifyOrExit(IsInstantTxContextValid(aTxGuard), txValid = false);

            extRx = FindExternalNodeById(aRxNodeId);
            VerifyOrExit((extRx != nullptr) && (extRx->mInstanceToken == rxInstanceToken) &&
                         (extRx->mPowerOffCount == rxPowerOffCount) && extRx->CanReceiveOnChannel(aChannel));
            VerifyOrExit(!action.mDrop && !psdu.empty() && (psdu.size() <= Radio::kMaxFrameSize));

            rxFrame.mLength = static_cast<uint16_t>(psdu.size());
            memcpy(rxFrame.mPsdu, psdu.data(), rxFrame.mLength);
        }

        {
            bool wantExtAck =
                aAckRequested && (aAckInfo.mNodeId == kInvalidNodeId) && (aAckInfo.mExtNodeId == kInvalidNodeId);
            ExternalRadioAck candidateAck;

            if (DeliverExternalRadioRxFrame(aRxNodeId, rxFrame, action, wantExtAck ? &candidateAck : nullptr) &&
                wantExtAck)
            {
                aAckInfo.mExtNodeId        = aRxNodeId;
                aAckInfo.mExtInstanceToken = rxInstanceToken;
                aAckInfo.mExtPowerOffCount = rxPowerOffCount;
                aAckInfo.mExtLength        = candidateAck.mLength;
                memcpy(aAckInfo.mExtPsdu, candidateAck.mPsdu, aAckInfo.mExtLength);
            }
        }
    }

    VerifyOrExit(IsInstantTxContextValid(aTxGuard), txValid = false);

exit:
    return txValid;
}

bool Core::DeliverExternalRadioRxFrame(uint32_t            aRxNodeId,
                                       const Radio::Frame &aRxFrame,
                                       const PacketAction &aAction,
                                       ExternalRadioAck   *aOutAck)
{
    bool gotAck = false;

    if (aAction.mDelayUs == 0)
    {
        uint64_t             resetCount = mResetCount;
        ExternalNode        *extRx      = FindExternalNodeById(aRxNodeId);
        uint64_t             rxInstanceToken;
        uint64_t             rxPowerOffCount;
        ExternalRadioRxFrame rxInfo;
        ExternalRadioAck     localAck;

        VerifyOrExit((extRx != nullptr) && extRx->mPowered);

        rxInstanceToken = extRx->mInstanceToken;
        rxPowerOffCount = extRx->mPowerOffCount;

        if (aAction.mDuplicate && (aAction.mDuplicateDelayUs > 0))
        {
            ScheduleRadioRxDelivery(aRxNodeId, aRxFrame, PacketImpairment::AddDelayUs(mNow, aAction.mDuplicateDelayUs));
        }

        rxInfo.mChannel     = aRxFrame.mChannel;
        rxInfo.mRssi        = aRxFrame.mInfo.mRxInfo.mRssi;
        rxInfo.mLqi         = aRxFrame.mInfo.mRxInfo.mLqi;
        rxInfo.mTimestampUs = aRxFrame.mInfo.mRxInfo.mTimestamp;
        rxInfo.mPsdu        = aRxFrame.GetPsdu();
        rxInfo.mLength      = aRxFrame.GetLength();

        {
            ExternalNodeCallbacks::RadioRxCallback callback = extRx->mCallbacks.mOnRadioRx;
            void                                  *context  = extRx->mCallbacks.mContext;

            mKpiTracker.RecordRxOutcome(aRxNodeId, aRxFrame.GetLength(), true);

            if (callback != nullptr)
            {
                callback(aRxNodeId, rxInfo, localAck, context);
            }
        }

        VerifyOrExit(mResetCount == resetCount);

        if (aAction.mDuplicate && (aAction.mDuplicateDelayUs == 0))
        {
            extRx = FindExternalNodeById(aRxNodeId);

            if ((extRx != nullptr) && (extRx->mInstanceToken == rxInstanceToken) &&
                (extRx->mPowerOffCount == rxPowerOffCount) &&
                (mRadioModel.IsTimedMode() ? extRx->CanReceiveTimedOnChannel(aRxFrame.mChannel)
                                           : extRx->CanReceiveOnChannel(aRxFrame.mChannel)))
            {
                ExternalNodeCallbacks::RadioRxCallback callback = extRx->mCallbacks.mOnRadioRx;
                void                                  *context  = extRx->mCallbacks.mContext;
                ExternalRadioAck                       dupAck;

                mKpiTracker.RecordRxOutcome(aRxNodeId, aRxFrame.GetLength(), true);

                if (callback != nullptr)
                {
                    callback(aRxNodeId, rxInfo, dupAck, context);
                }
            }
        }

        VerifyOrExit(mResetCount == resetCount);

        extRx = FindExternalNodeById(aRxNodeId);

        if ((extRx != nullptr) && (extRx->mInstanceToken == rxInstanceToken) &&
            (extRx->mPowerOffCount == rxPowerOffCount) &&
            (mRadioModel.IsTimedMode() ? extRx->CanReceiveTimedOnChannel(aRxFrame.mChannel) : extRx->mPowered) &&
            (aOutAck != nullptr) && (localAck.mLength > 0) && (localAck.mLength <= Radio::kMaxFrameSize))
        {
            *aOutAck = localAck;
            gotAck   = true;
        }
    }
    else
    {
        uint64_t primaryTimeUs = PacketImpairment::AddDelayUs(mNow, aAction.mDelayUs);

        ScheduleRadioRxDelivery(aRxNodeId, aRxFrame, primaryTimeUs);

        if (aAction.mDuplicate)
        {
            uint64_t dupTimeUs = PacketImpairment::AddDelayUs(primaryTimeUs, aAction.mDuplicateDelayUs);

            ScheduleRadioRxDelivery(aRxNodeId, aRxFrame, dupTimeUs);
        }
    }

exit:
    return gotAck;
}

void Core::CompleteExternalRadioTx(ExternalNode &aExtNode, const ExternalRadioAck *aAck, Error aError)
{
    uint32_t                                   nodeId   = aExtNode.mId;
    ExternalNodeCallbacks::RadioTxDoneCallback callback = aExtNode.mCallbacks.mOnRadioTxDone;
    void                                      *context  = aExtNode.mCallbacks.mContext;

    if (aError == kErrorChannelAccessFailure)
    {
        mKpiTracker.RecordTxOutcome(nodeId, false, false, true);
    }
    else if (aError == kErrorNone)
    {
        mKpiTracker.RecordTxOutcome(nodeId, (aAck != nullptr), (aAck != nullptr), false);
    }
    else if (aError == kErrorNoAck)
    {
        mKpiTracker.RecordTxOutcome(nodeId, true, false, false);
    }

    aExtNode.mTx.Reset();

    if (callback != nullptr)
    {
        callback(nodeId, aAck, aError, context);
    }
}

void Core::StartExternalTimedRadioTx(ExternalNode &aExtNode)
{
    ExternalNode::TxState &tx = aExtNode.mTx;

    if (tx.mCsmaCaEnabled)
    {
        tx.mPhase = ExternalNode::kTxCca;
        tx.mEventId =
            mScheduler.ScheduleAt(AddSafely(mNow, Radio::kCcaDurationUs), HandleExternalTimedTxCcaDone, &aExtNode);
    }
    else
    {
        tx.mPhase   = ExternalNode::kTxPendingTimed;
        tx.mEventId = mScheduler.ScheduleAt(mNow, HandleExternalTimedTxStart, &aExtNode);
    }
}

void Core::HandleExternalTimedTxStart(void *aContext)
{
    Core::Get().HandleExternalTimedTxStart(*static_cast<ExternalNode *>(aContext));
}

void Core::HandleExternalTimedTxStart(ExternalNode &aExtNode)
{
    ExternalNode::TxState &tx = aExtNode.mTx;

    tx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aExtNode.mPowered && (tx.mPhase == ExternalNode::kTxPendingTimed));

    StartExternalTimedTxOnAir(aExtNode);

exit:
    return;
}

void Core::HandleExternalTimedTxCcaDone(void *aContext)
{
    Core::Get().HandleExternalTimedTxCcaDone(*static_cast<ExternalNode *>(aContext));
}

void Core::HandleExternalTimedTxCcaDone(ExternalNode &aExtNode)
{
    ExternalNode::TxState &tx = aExtNode.mTx;
    double                 chRssi;

    tx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aExtNode.mPowered && (tx.mPhase == ExternalNode::kTxCca));

    chRssi = mRadioModel.SampleChannelRssi(aExtNode.ToRadioEndpoint(), tx.mChannel, *this);

    if (aExtNode.IsAckTxBusy() || (chRssi >= static_cast<double>(tx.mCcaThreshold)))
    {
        CompleteExternalRadioTx(aExtNode, nullptr, kErrorChannelAccessFailure);
        ExitNow();
    }

    StartExternalTimedTxOnAir(aExtNode);

exit:
    return;
}

void Core::StartExternalTimedTxOnAir(ExternalNode &aExtNode)
{
    ExternalNode::TxState  &tx       = aExtNode.mTx;
    uint32_t                txNodeId = aExtNode.mId;
    uint8_t                 channel  = tx.mChannel;
    int8_t                  txPower  = tx.mTxPower;
    Mac::TxFrame::ParseInfo txFrameInfo;
    Mac::Address            dstAddr;
    uint16_t                dstPanId = Mac::kPanIdBroadcast;
    uint64_t                txDurUs;

    if (aExtNode.IsAckTxBusy())
    {
        CompleteExternalRadioTx(aExtNode, nullptr, kErrorChannelAccessFailure);
        ExitNow();
    }

    {
        Radio::Frame txFrame(tx.mTxFrame);

        dstAddr.SetNone();

        if (txFrameInfo.ParseFrom(txFrame, Mac::Frame::kParseFully) == kErrorNone)
        {
            dstAddr  = txFrameInfo.mAddrs.mDestination;
            dstPanId = txFrameInfo.mPanIds.GetDestinationOr(Mac::kPanIdBroadcast);
        }

        txDurUs         = Radio::CalcFrameDurationUs(txFrame.GetLength());
        tx.mTxSfdTimeUs = mNow;

        mRadioModel.BeginTx(txNodeId, channel, txPower);
        mRadioModel.UpdateEnergyScans(channel, *this);

        tx.mPhase   = ExternalNode::kTxAir;
        tx.mEventId = mScheduler.ScheduleAt(AddSafely(mNow, txDurUs), HandleExternalTimedTxAirDone, &aExtNode);

        mKpiTracker.RecordTxStart(txNodeId, txFrame.GetLength(), txDurUs,
                                  KpiTracker::ClassifyMacFrameType(txFrame.GetPsdu(), txFrame.GetLength()));
        mPcap.WriteFrame(txFrame, mNow, OT_RADIO_RSSI_INVALID, OT_RADIO_LQI_NONE);
        NotifyPacketObservers(txNodeId, txPower, nullptr, txFrame, channel, mNow, txDurUs, dstAddr, dstPanId, nullptr);
    }

exit:
    return;
}

void Core::ScheduleExternalTimedTxAckTimeout(ExternalNode &aExtNode)
{
    ExternalNode::TxState &tx = aExtNode.mTx;
    uint64_t               timeoutTime;

    if (tx.mEventId != Scheduler::kInvalidEventId)
    {
        mScheduler.Cancel(tx.mEventId);
        tx.mEventId = Scheduler::kInvalidEventId;
    }

    timeoutTime = Max(mNow, AddSafely(tx.mTxEndTimeUs, Radio::kAckWaitTimeoutUs));
    tx.mPhase   = ExternalNode::kTxAckWaitTimeout;
    tx.mEventId = mScheduler.ScheduleAt(timeoutTime, HandleExternalTimedTxAckTimeout, &aExtNode);
}

void Core::HandleExternalTimedTxAirDone(void *aContext)
{
    Core::Get().HandleExternalTimedTxAirDone(*static_cast<ExternalNode *>(aContext));
}

void Core::HandleExternalTimedTxAirDone(ExternalNode &aExtNode)
{
    uint64_t                     resetCount = mResetCount;
    uint32_t                     txNodeId   = aExtNode.mId;
    uint64_t                     txToken    = aExtNode.mTx.mToken;
    std::vector<uint32_t>        txCandidates;
    std::vector<TimedRxDelivery> deliveries;
    Mac::TxFrame::ParseInfo      txFrameInfo;
    bool                         parsed;
    Mac::Address                 dstAddr;
    uint16_t                     dstPanId = Mac::kPanIdBroadcast;
    bool                         ackRequested;
    bool                         ackFramePending     = false;
    uint32_t                     ackNodeId           = kInvalidNodeId;
    uint64_t                     ackNodeResetCount   = 0;
    uint64_t                     ackNodeDisableCount = 0;
    int8_t                       ackRxRssi           = OT_RADIO_RSSI_INVALID;
    uint8_t                      channel;
    int8_t                       txPower;
    uint64_t                     txSfdTimeUs;
    RadioEndpoint                txEndpoint;
    Position                     txPos;

    aExtNode.mTx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aExtNode.mPowered && (aExtNode.mTx.mPhase == ExternalNode::kTxAir));

    txCandidates.swap(mTxCandidates);

    channel             = aExtNode.mTx.mChannel;
    txPower             = aExtNode.mTx.mTxPower;
    ackRequested        = aExtNode.mTx.mAckRequested;
    txSfdTimeUs         = aExtNode.mTx.mTxSfdTimeUs;
    txEndpoint          = aExtNode.ToRadioEndpoint();
    txEndpoint.mTxPower = txPower;

    {
        Radio::Frame txFrameCopy(aExtNode.mTx.mTxFrame);

        dstAddr.SetNone();
        parsed = (txFrameInfo.ParseFrom(txFrameCopy, Mac::Frame::kParseFully) == kErrorNone);

        if (parsed)
        {
            dstAddr  = txFrameInfo.mAddrs.mDestination;
            dstPanId = txFrameInfo.mPanIds.GetDestinationOr(Mac::kPanIdBroadcast);
        }

        txPos = Position{static_cast<double>(txEndpoint.mX), static_cast<double>(txEndpoint.mY),
                         static_cast<double>(txEndpoint.mZ)};
        mSpatialIndex.QueryRadius(txPos, mRadioModel.GetMaxSearchRadius(txEndpoint), txCandidates);

        for (uint32_t rxNodeId : txCandidates)
        {
            Node           *rxNode;
            int16_t         localRssi;
            int8_t          rxRssi;
            bool            fcsError = false;
            TimedRxDelivery delivery;

            if (rxNodeId == txNodeId)
            {
                continue;
            }

            rxNode = FindNodeById(rxNodeId);

            if (rxNode != nullptr)
            {
                bool matchesDst;
                bool framePending = false;

                if (!rxNode->IsPowered() || !rxNode->mRadio.CanReceiveTimedOnChannel(channel))
                {
                    continue;
                }

                matchesDst = parsed && rxNode->mRadio.Matches(dstAddr, dstPanId);

                if (!matchesDst && !rxNode->mRadio.mPromiscuous)
                {
                    continue;
                }

                if (!mRadioModel.EvaluateRxSuccess(txEndpoint, RadioEndpoint::FromNode(*rxNode), channel,
                                                   txFrameCopy.GetLength(), localRssi, *this, &fcsError))
                {
                    if (fcsError)
                    {
                        mKpiTracker.RecordRxOutcome(rxNodeId, txFrameCopy.GetLength(), false);
                    }

                    continue;
                }

                rxRssi                          = ClampToInt8(localRssi);
                delivery.mNodeId                = rxNodeId;
                delivery.mNodeResetCount        = rxNode->GetResetCount();
                delivery.mNodeDisableCount      = rxNode->mRadio.mDisableCount;
                delivery.mRssi                  = rxRssi;
                delivery.mIsExternal            = false;
                delivery.mAckedWithFramePending = false;
                delivery.mHasCustomPsdu         = false;

                if (mImpairment.HasRadioHook())
                {
                    RadioPacketInfo info;

                    info.mTxNodeId = txNodeId;
                    info.mRxNodeId = rxNodeId;
                    info.mChannel  = channel;
                    info.mRssi     = rxRssi;
                    info.mIsAck    = false;

                    delivery.mPsdu.assign(txFrameCopy.GetPsdu(), txFrameCopy.GetPsdu() + txFrameCopy.GetLength());
                    mImpairment.InvokeRadioHook(info, delivery.mPsdu, delivery.mAction);

                    VerifyOrExit(mResetCount == resetCount);

                    if (!IsExternalTxContextValid(txNodeId, txToken, ExternalNode::kTxAir))
                    {
                        break;
                    }

                    if (delivery.mAction.mDrop || delivery.mPsdu.empty() ||
                        (delivery.mPsdu.size() > Radio::kMaxFrameSize))
                    {
                        continue;
                    }

                    delivery.mHasCustomPsdu = true;

                    rxNode = FindNodeById(rxNodeId);

                    if ((rxNode == nullptr) || !rxNode->IsPowered() ||
                        (rxNode->GetResetCount() != delivery.mNodeResetCount) ||
                        (rxNode->mRadio.mDisableCount != delivery.mNodeDisableCount) ||
                        !rxNode->mRadio.CanReceiveTimedOnChannel(channel))
                    {
                        continue;
                    }
                }

                if (matchesDst && !dstAddr.IsNone() && !dstAddr.IsBroadcast() && ackRequested &&
                    txFrameInfo.mIsAckRequest && (ackNodeId == kInvalidNodeId))
                {
                    framePending        = rxNode->mRadio.HasFramePendingFor(txFrameInfo.mAddrs.mSource);
                    ackFramePending     = framePending;
                    ackNodeId           = rxNodeId;
                    ackNodeResetCount   = rxNode->GetResetCount();
                    ackNodeDisableCount = rxNode->mRadio.mDisableCount;
                    ackRxRssi           = rxRssi;
                }

                delivery.mAckedWithFramePending = framePending;
                deliveries.push_back(std::move(delivery));
            }
            else
            {
                ExternalNode *extRx = FindExternalNodeById(rxNodeId);
                uint64_t      rxInstanceToken;
                uint64_t      rxPowerOffCount;

                if ((extRx == nullptr) || !extRx->CanReceiveTimedOnChannel(channel))
                {
                    continue;
                }

                if (!mRadioModel.EvaluateRxSuccess(txEndpoint, extRx->ToRadioEndpoint(), channel,
                                                   txFrameCopy.GetLength(), localRssi, *this, &fcsError))
                {
                    if (fcsError)
                    {
                        mKpiTracker.RecordRxOutcome(rxNodeId, txFrameCopy.GetLength(), false);
                    }

                    continue;
                }

                rxRssi                     = ClampToInt8(localRssi);
                rxInstanceToken            = extRx->mInstanceToken;
                rxPowerOffCount            = extRx->mPowerOffCount;
                delivery.mNodeId           = rxNodeId;
                delivery.mExtInstanceToken = rxInstanceToken;
                delivery.mExtPowerOffCount = rxPowerOffCount;
                delivery.mRssi             = rxRssi;
                delivery.mIsExternal       = true;
                delivery.mHasCustomPsdu    = false;

                if (mImpairment.HasRadioHook())
                {
                    RadioPacketInfo info;

                    info.mTxNodeId = txNodeId;
                    info.mRxNodeId = rxNodeId;
                    info.mChannel  = channel;
                    info.mRssi     = rxRssi;
                    info.mIsAck    = false;

                    delivery.mPsdu.assign(txFrameCopy.GetPsdu(), txFrameCopy.GetPsdu() + txFrameCopy.GetLength());
                    mImpairment.InvokeRadioHook(info, delivery.mPsdu, delivery.mAction);

                    VerifyOrExit(mResetCount == resetCount);

                    if (!IsExternalTxContextValid(txNodeId, txToken, ExternalNode::kTxAir))
                    {
                        break;
                    }

                    extRx = FindExternalNodeById(rxNodeId);

                    if ((extRx == nullptr) || (extRx->mInstanceToken != rxInstanceToken) ||
                        (extRx->mPowerOffCount != rxPowerOffCount) || !extRx->CanReceiveTimedOnChannel(channel))
                    {
                        continue;
                    }

                    if (delivery.mAction.mDrop || delivery.mPsdu.empty() ||
                        (delivery.mPsdu.size() > Radio::kMaxFrameSize))
                    {
                        continue;
                    }

                    delivery.mHasCustomPsdu = true;
                }

                deliveries.push_back(std::move(delivery));
            }
        }

        VerifyOrExit((mResetCount == resetCount) && IsExternalTxContextValid(txNodeId, txToken, ExternalNode::kTxAir));

        mRadioModel.EndTx(txNodeId, channel);

        // Once the frame finishes airing, keep delivering to remaining receivers even if a callback cancels the sender.
        if (!ackRequested)
        {
            for (const TimedRxDelivery &delivery : deliveries)
            {
                VerifyOrExit(mResetCount == resetCount);
                IgnoreReturnValue(DeliverTimedRxFrame(txFrameCopy, txSfdTimeUs, delivery));
            }

            VerifyOrExit((mResetCount == resetCount) &&
                         IsExternalTxContextValid(txNodeId, txToken, ExternalNode::kTxAir));
            CompleteExternalRadioTx(*FindExternalNodeById(txNodeId), nullptr, kErrorNone);
            ExitNow();
        }

        {
            uint32_t extAckNodeId        = kInvalidNodeId;
            uint64_t extAckInstanceToken = 0;
            uint64_t extAckPowerOffCount = 0;
            uint16_t extAckLength        = 0;
            uint8_t  extAckPsdu[Radio::kMaxFrameSize];

            for (const TimedRxDelivery &delivery : deliveries)
            {
                bool             wantExtAck;
                ExternalRadioAck candidateAck;

                VerifyOrExit(mResetCount == resetCount);

                if (!delivery.mIsExternal)
                {
                    continue;
                }

                wantExtAck = (ackNodeId == kInvalidNodeId) && (extAckNodeId == kInvalidNodeId);

                if (DeliverTimedRxFrame(txFrameCopy, txSfdTimeUs, delivery, wantExtAck ? &candidateAck : nullptr) &&
                    wantExtAck)
                {
                    extAckNodeId        = delivery.mNodeId;
                    extAckInstanceToken = delivery.mExtInstanceToken;
                    extAckPowerOffCount = delivery.mExtPowerOffCount;
                    extAckLength        = candidateAck.mLength;
                    memcpy(extAckPsdu, candidateAck.mPsdu, extAckLength);
                }
            }

            VerifyOrExit(mResetCount == resetCount);

            if (IsExternalTxContextValid(txNodeId, txToken, ExternalNode::kTxAir))
            {
                ExternalNode *extTx   = FindExternalNodeById(txNodeId);
                Node         *ackNode = (ackNodeId != kInvalidNodeId) ? FindNodeById(ackNodeId) : nullptr;
                ExternalNode *extAckNode =
                    (extAckNodeId != kInvalidNodeId) ? FindExternalNodeById(extAckNodeId) : nullptr;

                extTx->mTx.mTxEndTimeUs = mNow;

                if ((ackNode != nullptr) && ackNode->IsPowered() && (ackNode->GetResetCount() == ackNodeResetCount) &&
                    (ackNode->mRadio.mDisableCount == ackNodeDisableCount) &&
                    ackNode->mRadio.CanReceiveTimedOnChannel(channel))
                {
                    extTx->mTx.mPhase               = ExternalNode::kTxAckTurnaround;
                    extTx->mTx.mAckNodeId           = ackNodeId;
                    extTx->mTx.mAckIsExternal       = false;
                    extTx->mTx.mAckFramePending     = ackFramePending;
                    extTx->mTx.mAckRxRssi           = ackRxRssi;
                    extTx->mTx.mAckNodeResetCount   = ackNodeResetCount;
                    extTx->mTx.mAckNodeDisableCount = ackNodeDisableCount;
                    ackNode->mRadio.mAckSelfNodeId  = ackNodeId;
                    ackNode->mRadio.mPendingAckCount++;
                    extTx->mTx.mEventId = mScheduler.ScheduleAt(AddSafely(mNow, Radio::kAckTurnaroundUs),
                                                                HandleExternalTimedTxAckStart, extTx);
                }
                else if ((extAckNode != nullptr) && (extAckNode->mInstanceToken == extAckInstanceToken) &&
                         (extAckNode->mPowerOffCount == extAckPowerOffCount) &&
                         extAckNode->CanReceiveTimedOnChannel(channel) && (extAckLength > 0) &&
                         (extAckLength <= Radio::kMaxFrameSize))
                {
                    extTx->mTx.mPhase               = ExternalNode::kTxAckTurnaround;
                    extTx->mTx.mAckNodeId           = extAckNodeId;
                    extTx->mTx.mAckIsExternal       = true;
                    extTx->mTx.mAckExtInstanceToken = extAckInstanceToken;
                    extTx->mTx.mAckExtPowerOffCount = extAckPowerOffCount;
                    extTx->mTx.mAckFrame.Reset();
                    extTx->mTx.mAckFrame.mChannel = channel;
                    extTx->mTx.mAckFrame.mLength  = extAckLength;
                    memcpy(extTx->mTx.mAckFrame.mPsdu, extAckPsdu, extAckLength);
                    extAckNode->mPendingAckCount++;
                    extTx->mTx.mEventId = mScheduler.ScheduleAt(AddSafely(mNow, Radio::kAckTurnaroundUs),
                                                                HandleExternalTimedTxAckStart, extTx);
                }
                else
                {
                    ScheduleExternalTimedTxAckTimeout(*extTx);
                }
            }
        }

        for (const TimedRxDelivery &delivery : deliveries)
        {
            VerifyOrExit(mResetCount == resetCount);

            if (!delivery.mIsExternal)
            {
                IgnoreReturnValue(DeliverTimedRxFrame(txFrameCopy, txSfdTimeUs, delivery));
            }
        }
    }

exit:
    txCandidates.clear();

    if (txCandidates.capacity() > mTxCandidates.capacity())
    {
        mTxCandidates.swap(txCandidates);
    }

    return;
}

void Core::HandleExternalTimedTxAckStart(void *aContext)
{
    Core::Get().HandleExternalTimedTxAckStart(*static_cast<ExternalNode *>(aContext));
}

void Core::HandleExternalTimedTxAckStart(ExternalNode &aExtNode)
{
    ExternalNode::TxState  &tx       = aExtNode.mTx;
    uint32_t                txNodeId = aExtNode.mId;
    uint32_t                ackNodeId;
    bool                    ackIsExternal;
    uint64_t                ackNodeResetCount;
    uint64_t                ackNodeDisableCount;
    uint64_t                ackExtInstanceToken;
    uint64_t                ackExtPowerOffCount;
    int8_t                  ackTxPower;
    uint8_t                 channel;
    Mac::TxFrame::ParseInfo txFrameInfo;
    uint64_t                ackDurUs;

    tx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aExtNode.mPowered && (tx.mPhase == ExternalNode::kTxAckTurnaround));

    ackNodeId           = tx.mAckNodeId;
    ackIsExternal       = tx.mAckIsExternal;
    ackNodeResetCount   = tx.mAckNodeResetCount;
    ackNodeDisableCount = tx.mAckNodeDisableCount;
    ackExtInstanceToken = tx.mAckExtInstanceToken;
    ackExtPowerOffCount = tx.mAckExtPowerOffCount;
    channel             = tx.mChannel;
    ClearExternalTxAckTarget(tx);

    ReleaseAck(ackNodeId, ackIsExternal, /* aOnAir */ false, ackExtInstanceToken, ackExtPowerOffCount);

    if (ackIsExternal)
    {
        ExternalNode *extAck = FindExternalNodeById(ackNodeId);

        if ((extAck == nullptr) || (extAck->mInstanceToken != ackExtInstanceToken) ||
            (extAck->mPowerOffCount != ackExtPowerOffCount) || !extAck->mPowered || !extAck->mRxOn ||
            (extAck->mChannel != channel) || extAck->mEnergyScanning || extAck->IsTxActive() || extAck->IsAckOnAir() ||
            (tx.mAckFrame.GetLength() == 0) || (tx.mAckFrame.GetLength() > Radio::kMaxFrameSize))
        {
            ScheduleExternalTimedTxAckTimeout(aExtNode);
            ExitNow();
        }

        extAck->mAckOnAirCount++;
        ackTxPower = extAck->mTxPower;
    }
    else
    {
        Node *ackNode = FindNodeById(ackNodeId);

        if ((ackNode == nullptr) || !ackNode->IsPowered() || (ackNode->GetResetCount() != ackNodeResetCount) ||
            (ackNode->mRadio.mDisableCount != ackNodeDisableCount) ||
            (ackNode->mRadio.mState == Radio::kStateDisabled) || ackNode->mRadio.mEnergyScanning ||
            ackNode->mRadio.IsTimedTxActive() || (ackNode->mRadio.mAckOnAirCount > 0))
        {
            ScheduleExternalTimedTxAckTimeout(aExtNode);
            ExitNow();
        }

        if ((txFrameInfo.ParseFrom(tx.mTxFrame, Mac::Frame::kParseFully) != kErrorNone) ||
            (GenerateAckFrame(*ackNode, tx.mTxFrame, txFrameInfo, tx.mAckFramePending, tx.mAckRxRssi, tx.mAckFrame) !=
             kErrorNone))
        {
            ScheduleExternalTimedTxAckTimeout(aExtNode);
            ExitNow();
        }

        tx.mAckFrame.mChannel          = channel;
        ackNode->mRadio.mAckSelfNodeId = ackNodeId;
        ackNode->mRadio.mAckOnAirCount++;
        ackTxPower = ackNode->mRadio.mTxPower;
    }

    tx.mAckSfdTimeUs        = mNow;
    tx.mAckNodeId           = ackNodeId;
    tx.mAckIsExternal       = ackIsExternal;
    tx.mAckNodeResetCount   = ackNodeResetCount;
    tx.mAckNodeDisableCount = ackNodeDisableCount;
    tx.mAckExtInstanceToken = ackExtInstanceToken;
    tx.mAckExtPowerOffCount = ackExtPowerOffCount;
    tx.mPhase               = ExternalNode::kTxAckAir;

    {
        Radio::Frame ackFrameCopy(tx.mAckFrame);

        ackDurUs = Radio::CalcFrameDurationUs(ackFrameCopy.GetLength());

        mRadioModel.BeginTx(ackNodeId, channel, ackTxPower);
        mRadioModel.UpdateEnergyScans(channel, *this);
        tx.mEventId = mScheduler.ScheduleAt(AddSafely(mNow, ackDurUs), HandleExternalTimedTxAckDone, &aExtNode);

        mKpiTracker.RecordTxStart(ackNodeId, ackFrameCopy.GetLength(), ackDurUs,
                                  KpiTracker::ClassifyMacFrameType(ackFrameCopy.GetPsdu(), ackFrameCopy.GetLength()));
        mPcap.WriteFrame(ackFrameCopy, mNow, OT_RADIO_RSSI_INVALID, OT_RADIO_LQI_NONE);
        NotifyAckPacketObservers(ackNodeId, ackTxPower, txNodeId, ackFrameCopy, channel, mNow, ackDurUs);
    }

exit:
    return;
}

void Core::HandleExternalTimedTxAckDone(void *aContext)
{
    Core::Get().HandleExternalTimedTxAckDone(*static_cast<ExternalNode *>(aContext));
}

void Core::HandleExternalTimedTxAckDone(ExternalNode &aExtNode)
{
    uint64_t               resetCount = mResetCount;
    uint32_t               txNodeId   = aExtNode.mId;
    uint64_t               txToken    = aExtNode.mTx.mToken;
    ExternalNode::TxState &tx         = aExtNode.mTx;
    uint32_t               ackNodeId;
    bool                   ackIsExternal;
    uint64_t               ackNodeResetCount;
    uint64_t               ackNodeDisableCount;
    uint64_t               ackExtInstanceToken;
    uint64_t               ackExtPowerOffCount;
    uint8_t                channel;
    uint64_t               ackSfdTimeUs;
    Error                  txError      = kErrorNoAck;
    ExternalRadioAck      *txDoneAckPtr = nullptr;
    ExternalRadioAck       txDoneAck;

    tx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aExtNode.mPowered && (tx.mPhase == ExternalNode::kTxAckAir));

    ackNodeId           = tx.mAckNodeId;
    ackIsExternal       = tx.mAckIsExternal;
    ackNodeResetCount   = tx.mAckNodeResetCount;
    ackNodeDisableCount = tx.mAckNodeDisableCount;
    ackExtInstanceToken = tx.mAckExtInstanceToken;
    ackExtPowerOffCount = tx.mAckExtPowerOffCount;
    channel             = tx.mChannel;
    ackSfdTimeUs        = tx.mAckSfdTimeUs;

    {
        Radio::Frame  ackFrame(tx.mAckFrame);
        RadioEndpoint ackEndpoint;
        bool          ackEndpointValid = false;
        bool          ackReceived      = false;

        if (ackIsExternal)
        {
            const ExternalNode *extAck = FindExternalNodeById(ackNodeId);

            if ((extAck != nullptr) && (extAck->mInstanceToken == ackExtInstanceToken) &&
                (extAck->mPowerOffCount == ackExtPowerOffCount) && extAck->mPowered)
            {
                ackEndpoint      = extAck->ToRadioEndpoint();
                ackEndpointValid = true;
            }
        }
        else
        {
            const Node *ackNode = FindNodeById(ackNodeId);

            if ((ackNode != nullptr) && ackNode->IsPowered() && (ackNode->GetResetCount() == ackNodeResetCount) &&
                (ackNode->mRadio.mDisableCount == ackNodeDisableCount))
            {
                ackEndpoint      = RadioEndpoint::FromNode(*ackNode);
                ackEndpointValid = true;
            }
        }

        if (ackEndpointValid)
        {
            int16_t ackRssi  = RadioModel::kRssiOutOfRange;
            bool    fcsError = false;

            if (mRadioModel.EvaluateRxSuccess(ackEndpoint, aExtNode.ToRadioEndpoint(), channel, ackFrame.GetLength(),
                                              ackRssi, *this, &fcsError))
            {
                ackFrame.mInfo.mRxInfo.mRssi      = ClampToInt8(ackRssi);
                ackFrame.mInfo.mRxInfo.mLqi       = kDefaultRxLqi;
                ackFrame.mInfo.mRxInfo.mTimestamp = ackSfdTimeUs;
                ackReceived                       = true;
            }
            else if (fcsError)
            {
                mKpiTracker.RecordRxOutcome(txNodeId, ackFrame.GetLength(), false);
            }
        }

        mRadioModel.EndTx(ackNodeId, channel);
        ReleaseAck(ackNodeId, ackIsExternal, /* aOnAir */ true, ackExtInstanceToken, ackExtPowerOffCount);

        // Keep `kTxAckAir` and `mToken` across the hook so reentrant cancellation invalidates completion without
        // double-releasing the ACK responder, and reentrant TX submissions still see `kErrorBusy`.
        ClearExternalTxAckTarget(tx);

        if (ackReceived && ApplyRadioAckImpairment(ackNodeId, txNodeId, channel, ackFrame))
        {
            memcpy(txDoneAck.mPsdu, ackFrame.GetPsdu(), ackFrame.GetLength());
            txDoneAck.mLength = ackFrame.GetLength();
            txDoneAck.mRssi   = ackFrame.mInfo.mRxInfo.mRssi;
            txDoneAck.mLqi    = ackFrame.mInfo.mRxInfo.mLqi;
            txDoneAckPtr      = &txDoneAck;
            txError           = kErrorNone;
        }

        VerifyOrExit((mResetCount == resetCount) &&
                     IsExternalTxContextValid(txNodeId, txToken, ExternalNode::kTxAckAir));

        if (txDoneAckPtr != nullptr)
        {
            mKpiTracker.RecordRxOutcome(txNodeId, txDoneAckPtr->mLength, true);
        }

        CompleteExternalRadioTx(*FindExternalNodeById(txNodeId), txDoneAckPtr, txError);
    }

exit:
    return;
}

void Core::HandleExternalTimedTxAckTimeout(void *aContext)
{
    Core::Get().HandleExternalTimedTxAckTimeout(*static_cast<ExternalNode *>(aContext));
}

void Core::HandleExternalTimedTxAckTimeout(ExternalNode &aExtNode)
{
    ExternalNode::TxState &tx = aExtNode.mTx;

    tx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aExtNode.mPowered && (tx.mPhase == ExternalNode::kTxAckWaitTimeout));

    CompleteExternalRadioTx(aExtNode, nullptr, kErrorNoAck);

exit:
    return;
}

void Core::HandleExternalInstantTx(void *aContext)
{
    Core::Get().HandleExternalInstantTx(*static_cast<ExternalNode *>(aContext));
}

void Core::HandleExternalInstantTx(ExternalNode &aExtNode)
{
    uint64_t                resetCount = mResetCount;
    uint32_t                txNodeId   = aExtNode.mId;
    uint64_t                txToken    = aExtNode.mTx.mToken;
    InstantTxGuard          txGuard    = InstantTxGuard::ForExternal(txNodeId, txToken);
    ExternalNode           *extTx;
    uint8_t                 channel;
    int8_t                  txPower;
    bool                    ackRequested;
    RadioEndpoint           txEndpoint;
    Mac::TxFrame::ParseInfo txFrameInfo;
    bool                    parsed;
    Mac::Address            dstAddr;
    uint16_t                dstPanId = Mac::kPanIdBroadcast;
    InstantAckInfo          ackInfo;
    ExternalRadioAck        txDoneAck;
    ExternalRadioAck       *txDoneAckPtr = nullptr;
    Error                   txError;
    Position                txPos;
    std::vector<uint32_t>   txCandidates;
    uint64_t                txDurUs;

    aExtNode.mTx.mEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aExtNode.mPowered && (aExtNode.mTx.mPhase == ExternalNode::kTxPendingInstant));

    if (mRadioModel.IsTimedMode())
    {
        StartExternalTimedRadioTx(aExtNode);
        ExitNow();
    }

    txCandidates.swap(mTxCandidates);

    {
        Radio::Frame txFrame(aExtNode.mTx.mTxFrame);

        channel      = aExtNode.mTx.mChannel;
        txPower      = aExtNode.mTx.mTxPower;
        ackRequested = aExtNode.mTx.mAckRequested;
        txError      = ackRequested ? kErrorNoAck : kErrorNone;

        aExtNode.mTx.mPhase = ExternalNode::kTxInstantActive;

        dstAddr.SetNone();
        parsed = (txFrameInfo.ParseFrom(txFrame, Mac::Frame::kParseFully) == kErrorNone);

        if (parsed)
        {
            dstAddr  = txFrameInfo.mAddrs.mDestination;
            dstPanId = txFrameInfo.mPanIds.GetDestinationOr(Mac::kPanIdBroadcast);
        }

        txDurUs = Radio::CalcFrameDurationUs(txFrame.GetLength());

        mKpiTracker.RecordTxStart(txNodeId, txFrame.GetLength(), txDurUs,
                                  KpiTracker::ClassifyMacFrameType(txFrame.GetPsdu(), txFrame.GetLength()));
        mPcap.WriteFrame(txFrame, mNow, OT_RADIO_RSSI_INVALID, OT_RADIO_LQI_NONE);
        NotifyPacketObservers(txNodeId, txPower, nullptr, txFrame, channel, mNow, txDurUs, dstAddr, dstPanId, nullptr);

        VerifyOrExit((mResetCount == resetCount) &&
                     IsExternalTxContextValid(txNodeId, txToken, ExternalNode::kTxInstantActive));

        extTx               = FindExternalNodeById(txNodeId);
        txEndpoint          = extTx->ToRadioEndpoint();
        txEndpoint.mTxPower = txPower;

        txPos = Position{static_cast<double>(txEndpoint.mX), static_cast<double>(txEndpoint.mY),
                         static_cast<double>(txEndpoint.mZ)};
        mSpatialIndex.QueryRadius(txPos, mRadioModel.GetMaxSearchRadius(txEndpoint), txCandidates);

        for (uint32_t rxNodeId : txCandidates)
        {
            Node *rxNode;

            if (rxNodeId == txNodeId)
            {
                continue;
            }

            rxNode = FindNodeById(rxNodeId);

            if (rxNode != nullptr)
            {
                bool matchesDst;

                if (!rxNode->IsPowered() || !rxNode->mRadio.CanReceiveOnChannel(channel))
                {
                    continue;
                }

                matchesDst = parsed && rxNode->mRadio.Matches(dstAddr, dstPanId);

                if (matchesDst || rxNode->mRadio.mPromiscuous)
                {
                    Radio::Frame  rxFrame(txFrame);
                    RadioEndpoint rxEndpoint = RadioEndpoint::FromNode(*rxNode);
                    int16_t       localRssi  = mRadioModel.ComputeRssi(txEndpoint, rxEndpoint);
                    PacketAction  action;

                    rxFrame.mInfo.mRxInfo.mTimestamp = mNow;

                    if (mRadioModel.ShouldDropPacket(txEndpoint, rxEndpoint, localRssi))
                    {
                        continue;
                    }

                    rxFrame.mInfo.mRxInfo.mRssi = ClampToInt8(localRssi);
                    rxFrame.mInfo.mRxInfo.mLqi  = kDefaultRxLqi;

                    if (mImpairment.HasRadioHook())
                    {
                        uint64_t             rxResetCount        = rxNode->GetResetCount();
                        uint64_t             rxRadioDisableCount = rxNode->mRadio.mDisableCount;
                        RadioPacketInfo      info;
                        std::vector<uint8_t> psdu(rxFrame.GetPsdu(), rxFrame.GetPsdu() + rxFrame.GetLength());

                        info.mTxNodeId = txNodeId;
                        info.mRxNodeId = rxNodeId;
                        info.mChannel  = channel;
                        info.mRssi     = rxFrame.mInfo.mRxInfo.mRssi;
                        info.mIsAck    = false;

                        mImpairment.InvokeRadioHook(info, psdu, action);

                        VerifyOrExit((mResetCount == resetCount) &&
                                     IsExternalTxContextValid(txNodeId, txToken, ExternalNode::kTxInstantActive));

                        rxNode = FindNodeById(rxNodeId);

                        if ((rxNode == nullptr) || !rxNode->IsPowered() || (rxNode->GetResetCount() != rxResetCount) ||
                            (rxNode->mRadio.mDisableCount != rxRadioDisableCount) ||
                            !rxNode->mRadio.CanReceiveOnChannel(channel))
                        {
                            continue;
                        }

                        if (action.mDrop || psdu.empty() || (psdu.size() > Radio::kMaxFrameSize))
                        {
                            continue;
                        }

                        rxFrame.mLength = static_cast<uint16_t>(psdu.size());
                        memcpy(rxFrame.mPsdu, psdu.data(), rxFrame.mLength);
                    }

                    if (matchesDst && !dstAddr.IsNone() && !dstAddr.IsBroadcast() && ackRequested &&
                        txFrameInfo.mIsAckRequest && (ackInfo.mNodeId == kInvalidNodeId))
                    {
                        bool framePending = rxNode->mRadio.HasFramePendingFor(txFrameInfo.mAddrs.mSource);

                        rxFrame.mInfo.mRxInfo.mAckedWithFramePending = framePending;
                        ackInfo.mNodeId                              = rxNodeId;
                        ackInfo.mNodeResetCount                      = rxNode->GetResetCount();
                        ackInfo.mNodeDisableCount                    = rxNode->mRadio.mDisableCount;
                        ackInfo.mFramePending                        = framePending;
                        ackInfo.mRxRssi                              = rxFrame.mInfo.mRxInfo.mRssi;
                    }

                    DeliverRadioRxFrame(*rxNode, rxFrame, action);

                    VerifyOrExit((mResetCount == resetCount) &&
                                 IsExternalTxContextValid(txNodeId, txToken, ExternalNode::kTxInstantActive));
                }
            }
            else
            {
                VerifyOrExit(DeliverInstantToExternalNode(txGuard, txEndpoint, rxNodeId, txFrame, channel, ackRequested,
                                                          ackInfo) &&
                             (mResetCount == resetCount));
            }
        }

        VerifyOrExit((mResetCount == resetCount) &&
                     IsExternalTxContextValid(txNodeId, txToken, ExternalNode::kTxInstantActive));

        extTx = FindExternalNodeById(txNodeId);

        if (ackRequested)
        {
            Radio::Frame ackFrame;

            if (DeliverInstantAck(txGuard, extTx->ToRadioEndpoint(), channel, txFrame, txFrameInfo, ackInfo, ackFrame))
            {
                memcpy(txDoneAck.mPsdu, ackFrame.GetPsdu(), ackFrame.GetLength());
                txDoneAck.mLength = ackFrame.GetLength();
                txDoneAck.mRssi   = ackFrame.mInfo.mRxInfo.mRssi;
                txDoneAck.mLqi    = ackFrame.mInfo.mRxInfo.mLqi;
                txDoneAckPtr      = &txDoneAck;
                txError           = kErrorNone;
            }
        }

        VerifyOrExit((mResetCount == resetCount) &&
                     IsExternalTxContextValid(txNodeId, txToken, ExternalNode::kTxInstantActive));

        extTx = FindExternalNodeById(txNodeId);

        if (txDoneAckPtr != nullptr)
        {
            mKpiTracker.RecordRxOutcome(txNodeId, txDoneAckPtr->mLength, true);
        }

        CompleteExternalRadioTx(*extTx, txDoneAckPtr, txError);
    }

exit:
    txCandidates.clear();

    if (txCandidates.capacity() > mTxCandidates.capacity())
    {
        mTxCandidates.swap(txCandidates);
    }

    return;
}

void Core::HandleExternalEnergyScanDone(void *aContext)
{
    Core::Get().HandleExternalEnergyScanDone(*static_cast<ExternalNode *>(aContext));
}

void Core::HandleExternalEnergyScanDone(ExternalNode &aExtNode)
{
    uint32_t                                      nodeId;
    uint8_t                                       scanChannel;
    int8_t                                        maxRssi;
    ExternalNodeCallbacks::EnergyScanDoneCallback callback;
    void                                         *context;

    aExtNode.mEnergyScanEventId = Scheduler::kInvalidEventId;

    VerifyOrExit(aExtNode.mPowered && aExtNode.mEnergyScanning);

    nodeId                      = aExtNode.mId;
    scanChannel                 = aExtNode.mEnergyScanChannel;
    callback                    = aExtNode.mCallbacks.mOnEnergyScanDone;
    context                     = aExtNode.mCallbacks.mContext;
    aExtNode.mEnergyScanning    = false;
    aExtNode.mEnergyScanChannel = 0;

    if (mRadioModel.IsTimedMode())
    {
        maxRssi = mRadioModel.EndEnergyScan(nodeId, scanChannel);

        if (maxRssi == OT_RADIO_RSSI_INVALID)
        {
            maxRssi = ClipRssiToInt8(mRadioModel.SampleChannelRssi(aExtNode.ToRadioEndpoint(), scanChannel, *this));
        }
    }
    else
    {
        IgnoreReturnValue(mRadioModel.EndEnergyScan(nodeId, scanChannel));
        maxRssi = Radio::kRadioSensitivity;
    }

    if (callback != nullptr)
    {
        callback(nodeId, maxRssi, context);
    }

exit:
    return;
}

void Core::MarkExternalPendingInfraIf(ExternalNode &aExtNode)
{
    VerifyOrExit(aExtNode.mPowered && aExtNode.mInfraIfEnabled && !aExtNode.mHasPendingInfraIfAction);

    aExtNode.mHasPendingInfraIfAction = true;
    mPendingExternalInfraIfNodes.push_back(aExtNode.mId);

exit:
    return;
}

void Core::ClearExternalPendingInfraIf(ExternalNode &aExtNode)
{
    aExtNode.mPendingInfraIfTx.clear();

    VerifyOrExit(aExtNode.mHasPendingInfraIfAction);

    aExtNode.mHasPendingInfraIfAction = false;
    mPendingExternalInfraIfNodes.erase(
        std::remove(mPendingExternalInfraIfNodes.begin(), mPendingExternalInfraIfNodes.end(), aExtNode.mId),
        mPendingExternalInfraIfNodes.end());

exit:
    return;
}

void Core::ProcessExternalInfraIf(uint32_t aNodeId)
{
    ExternalNode *extNode = FindExternalNodeById(aNodeId);
    uint64_t      resetCount;
    uint64_t      instanceToken;
    uint64_t      powerOffCount;
    uint64_t      infraIfDisableCount;

    VerifyOrExit(extNode != nullptr);

    extNode->mHasPendingInfraIfAction = false;

    resetCount          = mResetCount;
    instanceToken       = extNode->mInstanceToken;
    powerOffCount       = extNode->mPowerOffCount;
    infraIfDisableCount = extNode->mInfraIfDisableCount;

    while ((mResetCount == resetCount) && ((extNode = FindExternalNodeById(aNodeId)) != nullptr) &&
           (extNode->mInstanceToken == instanceToken) && (extNode->mPowerOffCount == powerOffCount) &&
           (extNode->mInfraIfDisableCount == infraIfDisableCount) && extNode->mPowered && extNode->mInfraIfEnabled &&
           !extNode->mPendingInfraIfTx.empty())
    {
        std::vector<uint8_t> packet = std::move(extNode->mPendingInfraIfTx.front());
        Ip6::Header          header;

        extNode->mPendingInfraIfTx.pop_front();

        if ((packet.size() < sizeof(Ip6::Header)) || (packet.size() > NumericLimits<uint16_t>::kMax))
        {
            continue;
        }

        memcpy(&header, packet.data(), sizeof(header));

        if (!header.IsVersion6())
        {
            continue;
        }

        DispatchInfraIfPacket(aNodeId, header, packet.data(), static_cast<uint16_t>(packet.size()),
                              /* aLinkSecurityEnabled */ true);
    }

exit:
    return;
}

} // namespace Nexus
} // namespace ot
