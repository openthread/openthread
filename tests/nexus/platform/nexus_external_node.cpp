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

ExternalNode::TxState::TxState(void) { Reset(); }

void ExternalNode::TxState::Reset(void)
{
    mPhase        = kTxIdle;
    mChannel      = 0;
    mTxPower      = 0;
    mAckRequested = false;
    mToken        = 0;
    mEventId      = Scheduler::kInvalidEventId;
    mTxFrame.Reset();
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

bool Core::IsExternalTxContextValid(uint32_t aTxNodeId, uint64_t aTxToken) const
{
    const ExternalNode *extTx = FindExternalNodeById(aTxNodeId);

    return (extTx != nullptr) && extTx->mPowered && (extTx->mTx.mToken == aTxToken) &&
           (extTx->mTx.mPhase == ExternalNode::kTxInstantActive);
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
    VerifyOrExit(!mRadioModel.IsTimedMode(), error = kErrorNotImplemented);
    VerifyOrExit((aRequest.mPsdu != nullptr) && (aRequest.mLength >= 1) && (aRequest.mLength <= Radio::kMaxFrameSize) &&
                     ot::Radio::IsChannelValid(aRequest.mChannel),
                 error = kErrorInvalidArgs);
    VerifyOrExit(!extNode->IsTxActive() && !extNode->mEnergyScanning && !extNode->IsAckTxBusy(), error = kErrorBusy);

    extNode->mTx.Reset();
    extNode->mTx.mToken            = mNextExternalTxToken++;
    extNode->mTx.mChannel          = aRequest.mChannel;
    extNode->mTx.mTxPower          = aRequest.mTxPower;
    extNode->mTx.mAckRequested     = aRequest.mAckRequested;
    extNode->mTx.mTxFrame.mChannel = aRequest.mChannel;
    extNode->mTx.mTxFrame.mLength  = aRequest.mLength;
    memcpy(extNode->mTx.mTxFrame.mPsdu, aRequest.mPsdu, aRequest.mLength);

    extNode->mTx.mPhase   = ExternalNode::kTxPendingInstant;
    extNode->mTx.mEventId = mScheduler.ScheduleAt(mNow, HandleExternalInstantTx, extNode);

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

    VerifyOrQuit(!aAckNode.IsAckTxBusy());

exit:
    return;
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

    if (aError == kErrorNone)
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

void Core::HandleExternalInstantTx(void *aContext)
{
    Core::Get().HandleExternalInstantTx(*static_cast<ExternalNode *>(aContext));
}

void Core::HandleExternalInstantTx(ExternalNode &aExtNode)
{
    uint32_t                txNodeId = aExtNode.mId;
    uint64_t                txToken  = aExtNode.mTx.mToken;
    InstantTxGuard          txGuard  = InstantTxGuard::ForExternal(txNodeId, txToken);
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
        CompleteExternalRadioTx(aExtNode, nullptr, kErrorNotImplemented);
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

        VerifyOrExit(IsExternalTxContextValid(txNodeId, txToken));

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

                        VerifyOrExit(IsExternalTxContextValid(txNodeId, txToken));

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

                    VerifyOrExit(IsExternalTxContextValid(txNodeId, txToken));
                }
            }
            else
            {
                VerifyOrExit(DeliverInstantToExternalNode(txGuard, txEndpoint, rxNodeId, txFrame, channel, ackRequested,
                                                          ackInfo));
            }
        }

        VerifyOrExit(IsExternalTxContextValid(txNodeId, txToken));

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

        VerifyOrExit(IsExternalTxContextValid(txNodeId, txToken));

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
