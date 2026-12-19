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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
#include <unistd.h>
#endif

#include <openthread/platform/radio.h>

#include "common/numeric_limits.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "platform/nexus_observer.hpp"

namespace ot {
namespace Nexus {

static constexpr uint8_t           kTestChannel  = 15;
static constexpr uint8_t           kOtherChannel = 20;
static constexpr Mac::PanId        kTestPanId    = 0x2468;
static constexpr Mac::ShortAddress kInProcShort  = 0x1001;
static constexpr Mac::ShortAddress kExtShort     = 0x2002;
static constexpr uint16_t          kImmAckLen    = 5;

#ifndef __EMSCRIPTEN__
class TempFile
{
public:
    TempFile(void)
    {
#if defined(__unix__) || defined(__APPLE__)
        static constexpr char kTemplate[] = "/tmp/nexus_test_ext_XXXXXX";

        int fd;

        memcpy(mPath, kTemplate, sizeof(kTemplate));
        fd = mkstemp(mPath);
        VerifyOrQuit(fd >= 0);
        VerifyOrQuit(close(fd) == 0);
#else
        snprintf(mPath, sizeof(mPath), "nexus_test_ext.pcapng");
#endif
    }

    ~TempFile(void) { IgnoreReturnValue(remove(mPath)); }

    const char *GetPath(void) const { return mPath; }

private:
    char mPath[64];
};
#endif // !__EMSCRIPTEN__

struct RecordedPacketEvent
{
    uint64_t             mTimestampUs   = 0;
    uint32_t             mSenderId      = kInvalidNodeId;
    uint32_t             mDestinationId = kInvalidNodeId;
    uint8_t              mChannel       = 0;
    uint64_t             mDurationUs    = 0;
    int8_t               mTxPowerDbm    = 0;
    bool                 mIsAck         = false;
    std::vector<uint8_t> mData;
};

class TestObserver : public Observer
{
public:
    void OnNodeStateChanged(Node *aNode) override { OT_UNUSED_VARIABLE(aNode); }

    void OnNodeRemoved(uint32_t aNodeId) override { mRemovedNodeIds.push_back(aNodeId); }

    void OnLinkUpdate(uint32_t aSrcId, uint32_t aDstId, bool aIsActive) override
    {
        OT_UNUSED_VARIABLE(aSrcId);
        OT_UNUSED_VARIABLE(aDstId);
        OT_UNUSED_VARIABLE(aIsActive);
    }

    void OnPacketEvent(const PacketEvent &aEvent) override
    {
        RecordedPacketEvent rec;

        rec.mTimestampUs   = aEvent.mTimestampUs;
        rec.mSenderId      = aEvent.mSenderId;
        rec.mDestinationId = aEvent.mDestinationId;
        rec.mChannel       = aEvent.mChannel;
        rec.mDurationUs    = aEvent.mDurationUs;
        rec.mTxPowerDbm    = aEvent.mTxPowerDbm;
        rec.mIsAck         = aEvent.mIsAck;

        if ((aEvent.mData != nullptr) && (aEvent.mLength > 0))
        {
            rec.mData.assign(aEvent.mData, aEvent.mData + aEvent.mLength);
        }

        mPacketEvents.push_back(std::move(rec));

        if ((mCore != nullptr) && (mUnregisterOnPacketNodeId != kInvalidNodeId) && (aEvent.mIsAck == mUnregisterOnAck))
        {
            uint32_t targetId = mUnregisterOnPacketNodeId;

            mUnregisterOnPacketNodeId = kInvalidNodeId;
            SuccessOrQuit(mCore->UnregisterExternalNode(targetId));
        }
    }

    void OnClearEvents(void) override { mClearCount++; }

    void OnHeartbeat(uint64_t aTimestampUs) override { OT_UNUSED_VARIABLE(aTimestampUs); }

    void DumpState(void) override {}

    bool IsConnected(void) const override { return true; }

    Core                            *mCore                     = nullptr;
    uint32_t                         mUnregisterOnPacketNodeId = kInvalidNodeId;
    bool                             mUnregisterOnAck          = false;
    std::vector<uint32_t>            mRemovedNodeIds;
    std::vector<RecordedPacketEvent> mPacketEvents;
    uint32_t                         mClearCount = 0;
};

struct RecordedRxFrame
{
    uint32_t             mNodeId      = kInvalidNodeId;
    uint8_t              mChannel     = 0;
    int8_t               mRssi        = OT_RADIO_RSSI_INVALID;
    uint8_t              mLqi         = 0;
    uint64_t             mTimestampUs = 0;
    uint64_t             mDeliveredUs = 0;
    std::vector<uint8_t> mPsdu;
};

struct RecordedTxDone
{
    uint32_t             mNodeId  = kInvalidNodeId;
    Error                mError   = kErrorFailed;
    uint64_t             mDoneUs  = 0;
    bool                 mHasAck  = false;
    int8_t               mAckRssi = OT_RADIO_RSSI_INVALID;
    uint8_t              mAckLqi  = 0;
    std::vector<uint8_t> mAckPsdu;
};

struct RecordedScanDone
{
    uint32_t mNodeId  = kInvalidNodeId;
    int8_t   mMaxRssi = OT_RADIO_RSSI_INVALID;
    uint64_t mDoneUs  = 0;
};

struct ExternalRecorder
{
    explicit ExternalRecorder(Core *aCore)
        : mCore(aCore)
    {
    }

    ExternalNodeCallbacks MakeCallbacks(void)
    {
        ExternalNodeCallbacks cb;

        cb.mOnRadioRx        = HandleRadioRx;
        cb.mOnRadioTxDone    = HandleRadioTxDone;
        cb.mOnEnergyScanDone = HandleEnergyScanDone;
        cb.mContext          = this;

        return cb;
    }

    static void BuildImmAck(uint8_t aDsn, ExternalRadioAck &aOutAck)
    {
        Radio::Frame ackFrame;

        ackFrame.mLength  = kImmAckLen;
        ackFrame.mPsdu[0] = 0x02;
        ackFrame.mPsdu[1] = 0x00;
        ackFrame.mPsdu[2] = aDsn;
        ackFrame.UpdateFcs();

        memcpy(aOutAck.mPsdu, ackFrame.GetPsdu(), ackFrame.GetLength());
        aOutAck.mLength = ackFrame.GetLength();
    }

    static void HandleRadioRx(uint32_t                    aNodeId,
                              const ExternalRadioRxFrame &aRxFrame,
                              ExternalRadioAck           &aOutAck,
                              void                       *aContext)
    {
        ExternalRecorder *self = static_cast<ExternalRecorder *>(aContext);
        RecordedRxFrame   rec;

        rec.mNodeId      = aNodeId;
        rec.mChannel     = aRxFrame.mChannel;
        rec.mRssi        = aRxFrame.mRssi;
        rec.mLqi         = aRxFrame.mLqi;
        rec.mTimestampUs = aRxFrame.mTimestampUs;
        rec.mDeliveredUs = (self->mCore != nullptr) ? self->mCore->GetNowMicro64() : 0;
        rec.mPsdu.assign(aRxFrame.mPsdu, aRxFrame.mPsdu + aRxFrame.mLength);
        self->mRxFrames.push_back(std::move(rec));

        if (self->mAutoAck && (aRxFrame.mLength >= 3) && ((aRxFrame.mPsdu[0] & 0x20) != 0))
        {
            BuildImmAck(aRxFrame.mPsdu[2], aOutAck);
        }
    }

    static void HandleRadioTxDone(uint32_t aNodeId, const ExternalRadioAck *aAck, Error aError, void *aContext)
    {
        ExternalRecorder *self = static_cast<ExternalRecorder *>(aContext);
        RecordedTxDone    rec;

        rec.mNodeId = aNodeId;
        rec.mError  = aError;
        rec.mDoneUs = (self->mCore != nullptr) ? self->mCore->GetNowMicro64() : 0;

        if (aAck != nullptr)
        {
            rec.mHasAck  = true;
            rec.mAckRssi = aAck->mRssi;
            rec.mAckLqi  = aAck->mLqi;
            rec.mAckPsdu.assign(aAck->mPsdu, aAck->mPsdu + aAck->mLength);
        }

        self->mTxDones.push_back(std::move(rec));
    }

    static void HandleEnergyScanDone(uint32_t aNodeId, int8_t aMaxRssi, void *aContext)
    {
        ExternalRecorder *self = static_cast<ExternalRecorder *>(aContext);
        RecordedScanDone  rec;

        rec.mNodeId  = aNodeId;
        rec.mMaxRssi = aMaxRssi;
        rec.mDoneUs  = (self->mCore != nullptr) ? self->mCore->GetNowMicro64() : 0;
        self->mScanDones.push_back(rec);
    }

    Core                         *mCore    = nullptr;
    bool                          mAutoAck = false;
    std::vector<RecordedRxFrame>  mRxFrames;
    std::vector<RecordedTxDone>   mTxDones;
    std::vector<RecordedScanDone> mScanDones;
};

static bool SpatialIndexContains(const Core &aCore, uint32_t aNodeId)
{
    std::vector<uint32_t> ids;

    aCore.GetSpatialIndex().QueryRadius(Position{0.0, 0.0, 0.0}, -1.0, ids);
    return std::find(ids.begin(), ids.end(), aNodeId) != ids.end();
}

static RadioModel::Params MakeDeterministicTimedParams(void)
{
    RadioModel::Params params = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);

    params.mShadowFadingSigmaDb  = 0.0;
    params.mTimeFadingSigmaMaxDb = 0.0;

    return params;
}

static std::vector<uint8_t> BuildDataFramePsdu(Mac::PanId          aPanId,
                                               Mac::ShortAddress   aSrcAddr,
                                               Mac::ShortAddress   aDstAddr,
                                               uint8_t             aDsn,
                                               bool                aAckRequest,
                                               uint16_t            aPayloadLen,
                                               uint8_t             aPayloadByte = 0x5a,
                                               Mac::Frame::Version aVersion     = Mac::Frame::kVersion2006)
{
    Radio::Frame                 frame;
    Mac::TxFrame::BuildInfo      buildInfo;
    Mac::TxFrame::PayloadBuilder payloadBuilder;
    Mac::TxFrame::ParseInfo      frameInfo;

    buildInfo.mType    = Mac::Frame::kTypeData;
    buildInfo.mVersion = aVersion;
    buildInfo.mAddrs.mSource.SetShort(aSrcAddr);
    buildInfo.mAddrs.mDestination.SetShort(aDstAddr);
    buildInfo.mPanIds.SetBothSourceDestination(aPanId);

    frame.PrepareHeaders(buildInfo, payloadBuilder);

    for (uint16_t i = 0; i < aPayloadLen; i++)
    {
        SuccessOrQuit(payloadBuilder.AppendUint8(aPayloadByte));
    }

    frame.FinishPayload(payloadBuilder);
    frame.SetAckRequest(aAckRequest);

    if (frame.GetFcsSize() == 0)
    {
        frame.mLength += 2;
    }

    SuccessOrQuit(frameInfo.ParseFrom(frame, Mac::Frame::kParseAddrFields));
    frameInfo.WriteSequenceNum(aDsn);
    frame.UpdateFcs();

    return std::vector<uint8_t>(frame.GetPsdu(), frame.GetPsdu() + frame.GetLength());
}

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
struct SubMacRxCapture
{
    uint32_t             mRxCount = 0;
    std::vector<uint8_t> mLastPsdu;
};

static void HandleSubMacPcap(const otRadioFrame *aFrame, bool aIsTx, void *aContext)
{
    SubMacRxCapture *capture = static_cast<SubMacRxCapture *>(aContext);

    if (!aIsTx && (aFrame != nullptr) && (aFrame->mPsdu != nullptr) && (aFrame->mLength > 0))
    {
        capture->mRxCount++;
        capture->mLastPsdu.assign(aFrame->mPsdu, aFrame->mPsdu + aFrame->mLength);
    }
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
                                      uint8_t             aDsn,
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
        SuccessOrQuit(payloadBuilder.AppendUint8(0x42));
    }

    txFrame.FinishPayload(payloadBuilder);
    txFrame.SetAckRequest(aAckRequest);

    SuccessOrQuit(frameInfo.ParseFrom(txFrame, Mac::Frame::kParseAddrFields));
    frameInfo.WriteSequenceNum(aDsn);

    txFrame.SetChannel(aChannel);
    txFrame.SetCsmaCaEnabled(aCsmaCaEnabled);
    txFrame.SetIsHeaderUpdated(true);
    txFrame.SetIsSecurityProcessed(true);
}
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

static void TestRegistrationAndErrors(void)
{
    Core               nexus;
    TestObserver       observer;
    ExternalRecorder   rec{&nexus};
    ExternalNodeConfig cfg;
    Node              *node0  = nullptr;
    Node              *node1  = nullptr;
    uint32_t           extId0 = 12345;
    uint32_t           extId1 = kInvalidNodeId;
    uint32_t           inProcCount;

    Log("---------------------------------------------------------------------------------------");
    Log("TestRegistrationAndErrors");

    nexus.AddObserver(observer);

    cfg.mX       = 5.0f;
    cfg.mY       = 10.0f;
    cfg.mZ       = 2.0f;
    cfg.mChannel = 0;
    VerifyOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), extId0) == kErrorInvalidArgs);
    VerifyOrQuit(extId0 == kInvalidNodeId);

    {
        ExternalNodeConfig offCfg;
        uint32_t           offId = kInvalidNodeId;
        RadioEndpoint      endpoint;

        offCfg.mChannel    = kTestChannel;
        offCfg.mPowered    = false;
        offCfg.mRadioRange = NAN;
        SuccessOrQuit(nexus.RegisterExternalNode(offCfg, rec.MakeCallbacks(), offId));
        VerifyOrQuit(nexus.FindRadioEndpoint(offId, endpoint));
        VerifyOrQuit(!endpoint.mPowered);
        VerifyOrQuit(endpoint.mRadioRange == 0.0f);
        VerifyOrQuit(nexus.SampleExternalNodeRssi(offId, kTestChannel) == OT_RADIO_RSSI_INVALID);
        VerifyOrQuit(nexus.StartExternalNodeEnergyScan(offId, kTestChannel, 5) == kErrorInvalidState);
        SuccessOrQuit(nexus.SetExternalNodeRadioRange(offId, -5.0f));
        VerifyOrQuit(nexus.FindRadioEndpoint(offId, endpoint));
        VerifyOrQuit(endpoint.mRadioRange == 0.0f);
        SuccessOrQuit(nexus.UnregisterExternalNode(offId));
    }

    nexus.Reset();
    observer.mRemovedNodeIds.clear();

    cfg.mChannel = kTestChannel;
    SuccessOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), extId0));
    VerifyOrQuit(extId0 == 0);
    VerifyOrQuit(nexus.SetStartTimeUs(1000ULL) == kErrorInvalidState);

    {
        Node *duplicateNode = nullptr;

        VerifyOrQuit(nexus.CreateNodeWithId(extId0, duplicateNode) == kErrorAlready);
        VerifyOrQuit(duplicateNode == nullptr);
    }

    SuccessOrQuit(nexus.UnregisterExternalNode(extId0));
    VerifyOrQuit(!nexus.HasExternalNode(extId0));
    SuccessOrQuit(nexus.SetStartTimeUs(2000ULL));
    VerifyOrQuit(nexus.GetNowMicro64() == 2000ULL);

    nexus.Reset();
    observer.mRemovedNodeIds.clear();

    node0 = &nexus.CreateNode();
    SuccessOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), extId0));

    node1 = &nexus.CreateNode();
    SuccessOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), extId1));

    VerifyOrQuit(node0->GetId() == 0);
    VerifyOrQuit(extId0 == 1);
    VerifyOrQuit(node1->GetId() == 2);
    VerifyOrQuit(extId1 == 3);

    {
        Node    *explicitNode = nullptr;
        uint32_t extIdAfter   = kInvalidNodeId;

        SuccessOrQuit(nexus.CreateNodeWithId(10, explicitNode));
        VerifyOrQuit(explicitNode != nullptr);
        VerifyOrQuit(explicitNode->GetId() == 10);

        SuccessOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), extIdAfter));
        VerifyOrQuit(extIdAfter == 11);
        SuccessOrQuit(nexus.UnregisterExternalNode(extIdAfter));
        SuccessOrQuit(nexus.RemoveNode(10));
        observer.mRemovedNodeIds.clear();
    }

    VerifyOrQuit(!nexus.HasExternalNode(node0->GetId()));
    VerifyOrQuit(!nexus.HasExternalNode(node1->GetId()));
    VerifyOrQuit(!nexus.HasExternalNode(999));
    VerifyOrQuit(nexus.HasExternalNode(extId0));
    VerifyOrQuit(nexus.HasExternalNode(extId1));
    VerifyOrQuit(nexus.FindNodeById(extId0) == nullptr);
    VerifyOrQuit(nexus.FindNodeById(extId1) == nullptr);

    inProcCount = 0;
    for (Node &node : nexus.GetNodes())
    {
        OT_UNUSED_VARIABLE(node);
        inProcCount++;
    }
    VerifyOrQuit(inProcCount == 2);
    VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 4);
    VerifyOrQuit(SpatialIndexContains(nexus, extId0));
    VerifyOrQuit(SpatialIndexContains(nexus, extId1));

    VerifyOrQuit(nexus.UnregisterExternalNode(999) == kErrorNotFound);
    VerifyOrQuit(nexus.UnregisterExternalNode(node0->GetId()) == kErrorNotFound);
    VerifyOrQuit(nexus.SetExternalNodePosition(999, 1.0f, 2.0f, 3.0f) == kErrorNotFound);
    VerifyOrQuit(nexus.SetExternalNodeRadioRange(999, 50.0f) == kErrorNotFound);
    VerifyOrQuit(nexus.SetExternalNodePowered(999, false) == kErrorNotFound);
    VerifyOrQuit(nexus.SetExternalNodeRadioState(999, kTestChannel, 0, true) == kErrorNotFound);
    VerifyOrQuit(nexus.SetExternalNodeRadioState(extId0, 0, 0, true) == kErrorInvalidArgs);
    VerifyOrQuit(nexus.SampleExternalNodeRssi(999, kTestChannel) == OT_RADIO_RSSI_INVALID);
    VerifyOrQuit(nexus.SampleExternalNodeRssi(extId0, 0) == OT_RADIO_RSSI_INVALID);
    VerifyOrQuit(nexus.SampleExternalNodeRssi(extId0, kTestChannel) == Radio::kRadioSensitivity);

    {
        ExternalRadioTxRequest req;
        uint8_t                samplePsdu[10] = {0x01, 0x00, 0x01};

        req.mChannel = kTestChannel;
        VerifyOrQuit(nexus.SubmitExternalRadioTx(999, req) == kErrorNotFound);
        VerifyOrQuit(nexus.SubmitExternalRadioTx(extId0, req) == kErrorInvalidArgs);

        req.mPsdu   = samplePsdu;
        req.mLength = 0;
        VerifyOrQuit(nexus.SubmitExternalRadioTx(extId0, req) == kErrorInvalidArgs);

        req.mLength = Radio::kMaxFrameSize + 1;
        VerifyOrQuit(nexus.SubmitExternalRadioTx(extId0, req) == kErrorInvalidArgs);

        req.mLength  = sizeof(samplePsdu);
        req.mChannel = 0;
        VerifyOrQuit(nexus.SubmitExternalRadioTx(extId0, req) == kErrorInvalidArgs);

        req.mChannel = kTestChannel;
        SuccessOrQuit(nexus.SetExternalNodePowered(extId0, false));
        VerifyOrQuit(nexus.SampleExternalNodeRssi(extId0, kTestChannel) == OT_RADIO_RSSI_INVALID);
        VerifyOrQuit(nexus.SubmitExternalRadioTx(extId0, req) == kErrorInvalidState);
        VerifyOrQuit(nexus.StartExternalNodeEnergyScan(extId0, kTestChannel, 5) == kErrorInvalidState);

        SuccessOrQuit(nexus.SetExternalNodePowered(extId0, true));
        SuccessOrQuit(nexus.SubmitExternalRadioTx(extId0, req));
        VerifyOrQuit(nexus.SubmitExternalRadioTx(extId0, req) == kErrorBusy);
        VerifyOrQuit(nexus.StartExternalNodeEnergyScan(extId0, kTestChannel, 5) == kErrorBusy);
        nexus.AdvanceTime(1);

        VerifyOrQuit(nexus.StartExternalNodeEnergyScan(999, kTestChannel, 5) == kErrorNotFound);
        VerifyOrQuit(nexus.StartExternalNodeEnergyScan(extId0, 0, 5) == kErrorInvalidArgs);
        SuccessOrQuit(nexus.StartExternalNodeEnergyScan(extId0, kTestChannel, 5));
        VerifyOrQuit(nexus.StartExternalNodeEnergyScan(extId0, kTestChannel, 5) == kErrorBusy);
        VerifyOrQuit(nexus.SubmitExternalRadioTx(extId0, req) == kErrorBusy);
        nexus.AdvanceTime(5);
        VerifyOrQuit(rec.mScanDones.size() == 1);
        VerifyOrQuit(rec.mScanDones[0].mMaxRssi == Radio::kRadioSensitivity);

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());
        VerifyOrQuit(nexus.SubmitExternalRadioTx(extId0, req) == kErrorNotImplemented);

        nexus.GetRadioModel().SetPreset(RadioModel::kInstantDefault);
        rec.mTxDones.clear();
        SuccessOrQuit(nexus.SubmitExternalRadioTx(extId0, req));
        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());
        nexus.AdvanceTime(0);
        VerifyOrQuit(rec.mTxDones.size() == 1);
        VerifyOrQuit(rec.mTxDones[0].mError == kErrorNotImplemented);
        nexus.GetRadioModel().SetPreset(RadioModel::kInstantDefault);
    }

    SuccessOrQuit(nexus.UnregisterExternalNode(extId0));
    VerifyOrQuit(!nexus.HasExternalNode(extId0));
    VerifyOrQuit(!SpatialIndexContains(nexus, extId0));
    VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 3);
    VerifyOrQuit(nexus.UnregisterExternalNode(extId0) == kErrorNotFound);
    VerifyOrQuit(observer.mRemovedNodeIds.size() == 1);
    VerifyOrQuit(observer.mRemovedNodeIds[0] == extId0);

    nexus.RemoveObserver(observer);
}

static void TestRegisterExternalNodeWithId(void)
{
    Core               nexus;
    ExternalRecorder   rec{&nexus};
    ExternalNodeConfig cfg;
    ExternalNodeConfig badCfg;
    RadioEndpoint      endpoint;

    Log("---------------------------------------------------------------------------------------");
    Log("TestRegisterExternalNodeWithId");

    cfg.mX          = 3.0f;
    cfg.mY          = 4.0f;
    cfg.mZ          = 1.0f;
    cfg.mRadioRange = 25.0f;
    cfg.mChannel    = kTestChannel;
    cfg.mTxPower    = -2;

    VerifyOrQuit(nexus.RegisterExternalNodeWithId(kBroadcastNodeId, cfg, rec.MakeCallbacks()) == kErrorInvalidArgs);
    VerifyOrQuit(!nexus.HasExternalNode(kBroadcastNodeId));
    VerifyOrQuit(nexus.RegisterExternalNodeWithId(kInvalidNodeId, cfg, rec.MakeCallbacks()) == kErrorInvalidArgs);
    VerifyOrQuit(!nexus.HasExternalNode(kInvalidNodeId));

    badCfg          = cfg;
    badCfg.mChannel = 10;
    VerifyOrQuit(nexus.RegisterExternalNodeWithId(50, badCfg, rec.MakeCallbacks()) == kErrorInvalidArgs);
    VerifyOrQuit(!nexus.HasExternalNode(50));

    badCfg.mChannel = 27;
    VerifyOrQuit(nexus.RegisterExternalNodeWithId(60, badCfg, rec.MakeCallbacks()) == kErrorInvalidArgs);
    VerifyOrQuit(!nexus.HasExternalNode(60));

    {
        uint32_t probeId = kInvalidNodeId;

        SuccessOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), probeId));
        VerifyOrQuit(probeId == 0);
    }

    nexus.Reset();

    {
        uint32_t afterZeroId = kInvalidNodeId;

        SuccessOrQuit(nexus.RegisterExternalNodeWithId(0, cfg, rec.MakeCallbacks()));
        SuccessOrQuit(nexus.UnregisterExternalNode(0));
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), afterZeroId));
        VerifyOrQuit(afterZeroId == 1);
    }

    nexus.Reset();

    {
        Node    *dupNode = nullptr;
        Node    *node10  = nullptr;
        uint32_t extId12 = kInvalidNodeId;
        uint32_t extId13 = kInvalidNodeId;

        SuccessOrQuit(nexus.RegisterExternalNodeWithId(1, cfg, rec.MakeCallbacks()));
        VerifyOrQuit(nexus.HasExternalNode(1));
        VerifyOrQuit(!nexus.HasExternalNode(0));
        VerifyOrQuit(nexus.FindNodeById(1) == nullptr);
        VerifyOrQuit(SpatialIndexContains(nexus, 1));
        VerifyOrQuit(nexus.SetStartTimeUs(1000ULL) == kErrorInvalidState);
        VerifyOrQuit(nexus.FindRadioEndpoint(1, endpoint));
        VerifyOrQuit(endpoint.mId == 1);
        VerifyOrQuit(endpoint.mX == 3.0f);
        VerifyOrQuit(endpoint.mY == 4.0f);
        VerifyOrQuit(endpoint.mZ == 1.0f);
        VerifyOrQuit(endpoint.mRadioRange == 25.0f);
        VerifyOrQuit(endpoint.mTxPower == -2);
        VerifyOrQuit(endpoint.mPowered);

        VerifyOrQuit(nexus.RegisterExternalNodeWithId(1, cfg, rec.MakeCallbacks()) == kErrorAlready);
        VerifyOrQuit(nexus.CreateNodeWithId(1, dupNode) == kErrorAlready);
        VerifyOrQuit(dupNode == nullptr);

        {
            Node &node2 = nexus.CreateNode();

            VerifyOrQuit(node2.GetId() == 2);
            VerifyOrQuit(nexus.RegisterExternalNodeWithId(2, cfg, rec.MakeCallbacks()) == kErrorAlready);
            VerifyOrQuit(!nexus.HasExternalNode(2));
        }

        SuccessOrQuit(nexus.RegisterExternalNodeWithId(10, cfg, rec.MakeCallbacks()));
        VerifyOrQuit(nexus.HasExternalNode(10));
        VerifyOrQuit(SpatialIndexContains(nexus, 10));
        VerifyOrQuit(nexus.FindRadioEndpoint(10, endpoint));
        VerifyOrQuit(endpoint.mId == 10);

        VerifyOrQuit(nexus.RegisterExternalNodeWithId(kBroadcastNodeId, cfg, rec.MakeCallbacks()) == kErrorInvalidArgs);
        VerifyOrQuit(nexus.RegisterExternalNodeWithId(kInvalidNodeId, cfg, rec.MakeCallbacks()) == kErrorInvalidArgs);
        badCfg.mChannel = 10;
        VerifyOrQuit(nexus.RegisterExternalNodeWithId(100, badCfg, rec.MakeCallbacks()) == kErrorInvalidArgs);
        VerifyOrQuit(nexus.RegisterExternalNodeWithId(10, badCfg, rec.MakeCallbacks()) == kErrorInvalidArgs);
        badCfg.mChannel = 27;
        VerifyOrQuit(nexus.RegisterExternalNodeWithId(200, badCfg, rec.MakeCallbacks()) == kErrorInvalidArgs);
        VerifyOrQuit(nexus.RegisterExternalNodeWithId(2, cfg, rec.MakeCallbacks()) == kErrorAlready);
        VerifyOrQuit(nexus.RegisterExternalNodeWithId(10, cfg, rec.MakeCallbacks()) == kErrorAlready);
        VerifyOrQuit(nexus.HasExternalNode(10));

        {
            Node &node11 = nexus.CreateNode();

            VerifyOrQuit(node11.GetId() == 11);
        }

        SuccessOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), extId12));
        VerifyOrQuit(extId12 == 12);

        SuccessOrQuit(nexus.RegisterExternalNodeWithId(5, cfg, rec.MakeCallbacks()));
        VerifyOrQuit(nexus.HasExternalNode(5));

        SuccessOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), extId13));
        VerifyOrQuit(extId13 == 13);

        SuccessOrQuit(nexus.UnregisterExternalNode(5));
        VerifyOrQuit(!nexus.HasExternalNode(5));
        VerifyOrQuit(!SpatialIndexContains(nexus, 5));
        SuccessOrQuit(nexus.RegisterExternalNodeWithId(5, cfg, rec.MakeCallbacks()));
        VerifyOrQuit(nexus.HasExternalNode(5));
        VerifyOrQuit(SpatialIndexContains(nexus, 5));

        SuccessOrQuit(nexus.UnregisterExternalNode(10));
        VerifyOrQuit(!nexus.HasExternalNode(10));
        SuccessOrQuit(nexus.CreateNodeWithId(10, node10));
        VerifyOrQuit(node10 != nullptr);
        VerifyOrQuit(node10->GetId() == 10);

        SuccessOrQuit(nexus.RemoveNode(2));
        VerifyOrQuit(nexus.FindNodeById(2) == nullptr);
        SuccessOrQuit(nexus.RegisterExternalNodeWithId(2, cfg, rec.MakeCallbacks()));
        VerifyOrQuit(nexus.HasExternalNode(2));
        VerifyOrQuit(nexus.FindRadioEndpoint(2, endpoint));
        VerifyOrQuit(endpoint.mId == 2);

        {
            Node &node14 = nexus.CreateNode();

            VerifyOrQuit(node14.GetId() == 14);
        }
    }

    nexus.Reset();

    {
        Node    *inProc10      = nullptr;
        uint32_t wrappedExt    = kInvalidNodeId;
        uint32_t nextExt       = kInvalidNodeId;
        uint32_t afterBcastExt = kInvalidNodeId;

        SuccessOrQuit(nexus.RegisterExternalNodeWithId(kInvalidNodeId - 1, cfg, rec.MakeCallbacks()));
        VerifyOrQuit(nexus.HasExternalNode(kInvalidNodeId - 1));

        SuccessOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), wrappedExt));
        VerifyOrQuit(wrappedExt == 0);

        SuccessOrQuit(nexus.CreateNodeWithId(10, inProc10));
        VerifyOrQuit(inProc10 != nullptr);

        SuccessOrQuit(nexus.UnregisterExternalNode(kInvalidNodeId - 1));
        SuccessOrQuit(nexus.RegisterExternalNodeWithId(kInvalidNodeId - 1, cfg, rec.MakeCallbacks()));

        {
            Node &afterOccupiedZero = nexus.CreateNode();

            VerifyOrQuit(afterOccupiedZero.GetId() == 1);
        }

        VerifyOrQuit(nexus.RegisterExternalNodeWithId(10, cfg, rec.MakeCallbacks()) == kErrorAlready);
        VerifyOrQuit(!nexus.HasExternalNode(10));
        VerifyOrQuit(nexus.RegisterExternalNodeWithId(kInvalidNodeId - 1, cfg, rec.MakeCallbacks()) == kErrorAlready);

        SuccessOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), nextExt));
        VerifyOrQuit(nextExt == 2);

        SuccessOrQuit(nexus.RegisterExternalNodeWithId(kBroadcastNodeId - 1, cfg, rec.MakeCallbacks()));
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, rec.MakeCallbacks(), afterBcastExt));
        VerifyOrQuit(afterBcastExt == kBroadcastNodeId + 1);
        VerifyOrQuit(!nexus.HasExternalNode(kBroadcastNodeId));
        VerifyOrQuit(nexus.FindNodeById(kBroadcastNodeId) == nullptr);
    }

    nexus.Reset();

    {
        struct ReplaceSelfCtx
        {
            Core              *mCore = nullptr;
            ExternalNodeConfig mConfig;
            ExternalRecorder  *mReplacementRec = nullptr;
            uint32_t           mRxCount        = 0;
        } replaceCtx;

        ExternalRecorder       txRec{&nexus};
        ExternalRecorder       replacementRec{&nexus};
        ExternalNodeCallbacks  replaceCb;
        std::vector<uint8_t>   psdu = BuildDataFramePsdu(kTestPanId, kInProcShort, kExtShort, 0xa0, true, 12);
        ExternalRadioTxRequest req;

        replaceCtx.mCore           = &nexus;
        replaceCtx.mConfig         = cfg;
        replaceCtx.mReplacementRec = &replacementRec;

        replaceCb.mContext   = &replaceCtx;
        replaceCb.mOnRadioRx = [](uint32_t aNodeId, const ExternalRadioRxFrame &aRxFrame, ExternalRadioAck &aOutAck,
                                  void *aContext) {
            auto *ctx = static_cast<ReplaceSelfCtx *>(aContext);

            ctx->mRxCount++;
            if (aRxFrame.mLength >= 3)
            {
                ExternalRecorder::BuildImmAck(aRxFrame.mPsdu[2], aOutAck);
            }

            SuccessOrQuit(ctx->mCore->UnregisterExternalNode(aNodeId));
            SuccessOrQuit(
                ctx->mCore->RegisterExternalNodeWithId(aNodeId, ctx->mConfig, ctx->mReplacementRec->MakeCallbacks()));
        };

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aPsdu);
                OT_UNUSED_VARIABLE(aContext);

                if (!aInfo.mIsAck)
                {
                    aAction.mDuplicate        = true;
                    aAction.mDuplicateDelayUs = 0;
                }
            });

        SuccessOrQuit(nexus.RegisterExternalNodeWithId(1, cfg, txRec.MakeCallbacks()));
        SuccessOrQuit(nexus.RegisterExternalNodeWithId(2, cfg, replaceCb));

        req.mPsdu         = psdu.data();
        req.mLength       = static_cast<uint16_t>(psdu.size());
        req.mChannel      = kTestChannel;
        req.mTxPower      = 0;
        req.mAckRequested = true;

        SuccessOrQuit(nexus.SubmitExternalRadioTx(1, req));
        nexus.AdvanceTime(1);

        VerifyOrQuit(replaceCtx.mRxCount == 1);
        VerifyOrQuit(nexus.HasExternalNode(2));
        VerifyOrQuit(replacementRec.mRxFrames.empty());
        VerifyOrQuit(txRec.mTxDones.size() == 1);
        VerifyOrQuit(txRec.mTxDones[0].mError == kErrorNoAck);
        VerifyOrQuit(!txRec.mTxDones[0].mHasAck);

        nexus.SetRadioImpairmentHook(nullptr);
    }

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    nexus.Reset();

    {
        Node                  *inProc = nullptr;
        SubMacRxCapture        subMacCap;
        ExternalRecorder       extRec{&nexus};
        ExternalNodeConfig     extCfg;
        std::vector<uint8_t>   psdu = BuildDataFramePsdu(kTestPanId, kExtShort, kInProcShort, 0xa1, true, 12);
        ExternalRadioTxRequest req;

        SuccessOrQuit(nexus.CreateNodeWithId(1, inProc));
        VerifyOrQuit(inProc != nullptr);
        VerifyOrQuit(inProc->GetId() == 1);

        inProc->SetPosition(0.0f, 0.0f, 0.0f);
        SetupRawRadioNode(*inProc, kTestPanId, kInProcShort, kTestChannel);
        inProc->Get<Mac::SubMac>().SetPcapCallback(HandleSubMacPcap, &subMacCap);

        extCfg.mX       = 5.0f;
        extCfg.mChannel = kTestChannel;
        extCfg.mTxPower = 0;
        extRec.mAutoAck = true;
        SuccessOrQuit(nexus.RegisterExternalNodeWithId(2, extCfg, extRec.MakeCallbacks()));

        req.mPsdu         = psdu.data();
        req.mLength       = static_cast<uint16_t>(psdu.size());
        req.mChannel      = kTestChannel;
        req.mTxPower      = 0;
        req.mAckRequested = true;

        SuccessOrQuit(nexus.SubmitExternalRadioTx(2, req));
        nexus.AdvanceTime(0);

        VerifyOrQuit(subMacCap.mRxCount == 1);
        VerifyOrQuit(extRec.mTxDones.size() == 1);
        VerifyOrQuit(extRec.mTxDones[0].mNodeId == 2);
        VerifyOrQuit(extRec.mTxDones[0].mError == kErrorNone);
        VerifyOrQuit(extRec.mTxDones[0].mHasAck);
        VerifyOrQuit(extRec.mTxDones[0].mAckPsdu.size() == kImmAckLen);
        VerifyOrQuit(extRec.mTxDones[0].mAckPsdu[2] == 0xa1);

        PrepareScheduledDataFrame(*inProc, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0xa2, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&inProc->GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(2);

        VerifyOrQuit(extRec.mRxFrames.size() == 1);
        VerifyOrQuit(extRec.mRxFrames[0].mNodeId == 2);
        VerifyOrQuit(extRec.mRxFrames[0].mChannel == kTestChannel);
        VerifyOrQuit(extRec.mRxFrames[0].mPsdu[2] == 0xa2);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(1) != nullptr);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(1)->mTxAcked == 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(2) != nullptr);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(2)->mMacAckFrames == 1);

        inProc->Get<Mac::SubMac>().SetPcapCallback(nullptr, nullptr);
    }
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
}

static void TestInstantRadioExternalAndHybrid(void)
{
    Core               nexus;
    TestObserver       observer;
    ExternalRecorder   recA{&nexus};
    ExternalRecorder   recB{&nexus};
    ExternalNodeConfig cfgA;
    ExternalNodeConfig cfgB;
    uint32_t           extA = kInvalidNodeId;
    uint32_t           extB = kInvalidNodeId;
#ifndef __EMSCRIPTEN__
    TempFile pcapFile;
#endif

    Log("---------------------------------------------------------------------------------------");
    Log("TestInstantRadioExternalAndHybrid");

    nexus.AddObserver(observer);
#ifndef __EMSCRIPTEN__
    SuccessOrQuit(nexus.StartPcap(pcapFile.GetPath()));
#endif

    cfgA.mX       = 0.0f;
    cfgA.mY       = 0.0f;
    cfgA.mChannel = kTestChannel;
    cfgA.mTxPower = 0;

    cfgB.mX       = 10.0f;
    cfgB.mY       = 0.0f;
    cfgB.mChannel = kTestChannel;
    cfgB.mTxPower = 0;

    recB.mAutoAck = true;

    SuccessOrQuit(nexus.RegisterExternalNode(cfgA, recA.MakeCallbacks(), extA));
    SuccessOrQuit(nexus.RegisterExternalNode(cfgB, recB.MakeCallbacks(), extB));

    {
        std::vector<uint8_t>   psdu = BuildDataFramePsdu(kTestPanId, kInProcShort, kExtShort, 0x11, true, 16);
        ExternalRadioTxRequest req;
        const NodeKpi         *kpiA;
        const NodeKpi         *kpiB;

        req.mPsdu         = psdu.data();
        req.mLength       = static_cast<uint16_t>(psdu.size());
        req.mChannel      = kTestChannel;
        req.mTxPower      = 0;
        req.mAckRequested = true;

        SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
        nexus.AdvanceTime(0);

        VerifyOrQuit(recB.mRxFrames.size() == 1);
        VerifyOrQuit(recB.mRxFrames[0].mChannel == kTestChannel);
        VerifyOrQuit(recB.mRxFrames[0].mPsdu == psdu);
        VerifyOrQuit(recA.mTxDones.size() == 1);
        VerifyOrQuit(recA.mTxDones[0].mError == kErrorNone);
        VerifyOrQuit(recA.mTxDones[0].mHasAck);
        VerifyOrQuit(recA.mTxDones[0].mAckPsdu.size() == kImmAckLen);
        VerifyOrQuit(recA.mTxDones[0].mAckPsdu[2] == 0x11);

        kpiA = nexus.GetKpiTracker().GetNodeKpi(extA);
        kpiB = nexus.GetKpiTracker().GetNodeKpi(extB);

        VerifyOrQuit(kpiA != nullptr);
        VerifyOrQuit(kpiB != nullptr);
        VerifyOrQuit(kpiA->mTxFrames == 1);
        VerifyOrQuit(kpiA->mMacDataFrames == 1);
        VerifyOrQuit(kpiA->mTxAcked == 1);
        VerifyOrQuit(kpiA->mRxOk == 1);
        VerifyOrQuit(kpiB->mRxOk == 1);
        VerifyOrQuit(kpiB->mTxFrames == 1);
        VerifyOrQuit(kpiB->mMacAckFrames == 1);

#ifndef __EMSCRIPTEN__
        VerifyOrQuit(nexus.GetPcapFrameCount() == 2);
#endif
        VerifyOrQuit(observer.mPacketEvents.size() == 2);
        VerifyOrQuit(observer.mPacketEvents[0].mSenderId == extA);
        VerifyOrQuit(!observer.mPacketEvents[0].mIsAck);
        VerifyOrQuit(observer.mPacketEvents[1].mSenderId == extB);
        VerifyOrQuit(observer.mPacketEvents[1].mDestinationId == extA);
        VerifyOrQuit(observer.mPacketEvents[1].mIsAck);

        SuccessOrQuit(nexus.SetExternalNodeRadioRange(extA, 5.0f));
        SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
        nexus.AdvanceTime(0);
        VerifyOrQuit(recB.mRxFrames.size() == 1);
        VerifyOrQuit(recA.mTxDones.size() == 2);
        VerifyOrQuit(recA.mTxDones[1].mError == kErrorNoAck);
        VerifyOrQuit(!recA.mTxDones[1].mHasAck);

        SuccessOrQuit(nexus.SetExternalNodePosition(extB, 3.0f, 0.0f, 0.0f));
        SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
        nexus.AdvanceTime(0);
        VerifyOrQuit(recB.mRxFrames.size() == 2);
        VerifyOrQuit(recA.mTxDones.size() == 3);
        VerifyOrQuit(recA.mTxDones[2].mError == kErrorNone);

        SuccessOrQuit(nexus.SetExternalNodeRadioState(extB, kOtherChannel, 0, true));
        SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
        nexus.AdvanceTime(0);
        VerifyOrQuit(recB.mRxFrames.size() == 2);
        VerifyOrQuit(recA.mTxDones[3].mError == kErrorNoAck);

        SuccessOrQuit(nexus.SetExternalNodeRadioState(extB, kTestChannel, 0, false));
        SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
        nexus.AdvanceTime(0);
        VerifyOrQuit(recB.mRxFrames.size() == 2);
        VerifyOrQuit(recA.mTxDones[4].mError == kErrorNoAck);

        SuccessOrQuit(nexus.SetExternalNodeRadioState(extB, kTestChannel, 0, true));
        req.mAckRequested = false;
        SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
        nexus.AdvanceTime(0);
        VerifyOrQuit(recB.mRxFrames.size() == 3);
        VerifyOrQuit(recA.mTxDones[5].mError == kErrorNone);
        VerifyOrQuit(!recA.mTxDones[5].mHasAck);

        SuccessOrQuit(nexus.SetExternalNodeRadioRange(extA, 0.0f));
        SuccessOrQuit(nexus.SetExternalNodePosition(extB, 10.0f, 0.0f, 0.0f));
        SuccessOrQuit(nexus.SetExternalNodeRadioRange(extB, 5.0f));
        {
            uint64_t ackFramesBefore = nexus.GetKpiTracker().GetNodeKpi(extB)->mMacAckFrames;

            req.mAckRequested = true;
            SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
            nexus.AdvanceTime(0);
            VerifyOrQuit(recB.mRxFrames.size() == 4);
            VerifyOrQuit(recA.mTxDones.size() == 7);
            VerifyOrQuit(recA.mTxDones[6].mError == kErrorNoAck);
            VerifyOrQuit(!recA.mTxDones[6].mHasAck);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(extB)->mMacAckFrames == ackFramesBefore + 1);
        }
        SuccessOrQuit(nexus.SetExternalNodeRadioRange(extB, 0.0f));
    }

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    {
        Node           &inProc = nexus.CreateNode();
        SubMacRxCapture subMacCap;

        inProc.SetPosition(5.0f, 0.0f, 0.0f);
        SetupRawRadioNode(inProc, kTestPanId, kInProcShort, kTestChannel);
        inProc.Get<Mac::SubMac>().SetPcapCallback(HandleSubMacPcap, &subMacCap);

        {
            std::vector<uint8_t>   psdu = BuildDataFramePsdu(kTestPanId, kExtShort, kInProcShort, 0x22, true, 12);
            ExternalRadioTxRequest req;

            req.mPsdu         = psdu.data();
            req.mLength       = static_cast<uint16_t>(psdu.size());
            req.mChannel      = kTestChannel;
            req.mTxPower      = 0;
            req.mAckRequested = true;

            recA.mTxDones.clear();
            SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
            nexus.AdvanceTime(0);

            VerifyOrQuit(subMacCap.mRxCount == 1);
            VerifyOrQuit(recA.mTxDones.size() == 1);
            VerifyOrQuit(recA.mTxDones[0].mError == kErrorNone);
            VerifyOrQuit(recA.mTxDones[0].mHasAck);
            VerifyOrQuit(recA.mTxDones[0].mAckPsdu.size() == kImmAckLen);
            VerifyOrQuit(recA.mTxDones[0].mAckPsdu[2] == 0x22);
        }

        {
            std::vector<uint8_t> psdu =
                BuildDataFramePsdu(kTestPanId, kExtShort, kInProcShort, 0x33, true, 12, 0x77, Mac::Frame::kVersion2015);
            ExternalRadioTxRequest req;

            req.mPsdu         = psdu.data();
            req.mLength       = static_cast<uint16_t>(psdu.size());
            req.mChannel      = kTestChannel;
            req.mTxPower      = 0;
            req.mAckRequested = true;

            recA.mTxDones.clear();
            SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
            nexus.AdvanceTime(0);

            VerifyOrQuit(subMacCap.mRxCount == 2);
            VerifyOrQuit(recA.mTxDones.size() == 1);
            VerifyOrQuit(recA.mTxDones[0].mError == kErrorNone);
            VerifyOrQuit(recA.mTxDones[0].mHasAck);
            VerifyOrQuit(recA.mTxDones[0].mAckPsdu.size() > kImmAckLen);
            VerifyOrQuit((recA.mTxDones[0].mAckPsdu[0] & 0x07) == 0x02);
            VerifyOrQuit(((recA.mTxDones[0].mAckPsdu[1] >> 4) & 0x03) == 0x02);
            VerifyOrQuit(recA.mTxDones[0].mAckPsdu[2] == 0x33);
        }

        {
            uint64_t txAckedBefore = (nexus.GetKpiTracker().GetNodeKpi(inProc.GetId()) != nullptr)
                                         ? nexus.GetKpiTracker().GetNodeKpi(inProc.GetId())->mTxAcked
                                         : 0;
            uint64_t extAckBefore  = nexus.GetKpiTracker().GetNodeKpi(extB)->mMacAckFrames;

            recB.mRxFrames.clear();
            PrepareScheduledDataFrame(inProc, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x44, true, false, 18);
            SuccessOrQuit(otPlatRadioScheduleTx(&inProc.GetInstance(), nexus.GetNowMicro64() + 100));
            nexus.AdvanceTime(2);

            VerifyOrQuit(recB.mRxFrames.size() == 1);
            VerifyOrQuit(recB.mRxFrames[0].mPsdu[2] == 0x44);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(inProc.GetId())->mTxAcked == txAckedBefore + 1);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(extB)->mMacAckFrames == extAckBefore + 1);
        }

        {
            Node &scanNode = nexus.CreateNode();

            scanNode.SetPosition(5.0f, 0.0f, 0.0f);
            recB.mRxFrames.clear();
            SuccessOrQuit(scanNode.Get<Mac::Mac>().ActiveScan(
                1u << kTestChannel, 5,
                [](otActiveScanResult *aResult, void *aContext) {
                    OT_UNUSED_VARIABLE(aResult);
                    OT_UNUSED_VARIABLE(aContext);
                },
                nullptr));
            nexus.AdvanceTime(10);

            VerifyOrQuit(!recB.mRxFrames.empty());
            VerifyOrQuit(recB.mRxFrames[0].mChannel == kTestChannel);
        }

        inProc.Get<Mac::SubMac>().SetPcapCallback(nullptr, nullptr);
    }
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

#ifndef __EMSCRIPTEN__
    nexus.StopPcap();
#endif
    nexus.RemoveObserver(observer);
}

static void TestRssiAndEnergyScan(void)
{
    Log("---------------------------------------------------------------------------------------");
    Log("TestRssiAndEnergyScan");

    {
        Core                   nexus;
        ExternalRecorder       recTx{&nexus};
        ExternalRecorder       recScan{&nexus};
        ExternalNodeConfig     cfg;
        uint32_t               extTx   = kInvalidNodeId;
        uint32_t               extScan = kInvalidNodeId;
        std::vector<uint8_t>   psdu    = BuildDataFramePsdu(kTestPanId, kInProcShort, kExtShort, 0x51, false, 12);
        ExternalRadioTxRequest req;

        cfg.mChannel = kTestChannel;
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, recTx.MakeCallbacks(), extTx));
        cfg.mX = 5.0f;
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, recScan.MakeCallbacks(), extScan));

        VerifyOrQuit(nexus.SampleExternalNodeRssi(extScan, kTestChannel) == Radio::kRadioSensitivity);

        SuccessOrQuit(nexus.StartExternalNodeEnergyScan(extScan, kTestChannel, 5));

        req.mPsdu         = psdu.data();
        req.mLength       = static_cast<uint16_t>(psdu.size());
        req.mChannel      = kTestChannel;
        req.mAckRequested = false;

        SuccessOrQuit(nexus.SubmitExternalRadioTx(extTx, req));
        nexus.AdvanceTimeUs(2000);
        VerifyOrQuit(recScan.mRxFrames.empty());
        VerifyOrQuit(recScan.mScanDones.empty());

        nexus.AdvanceTimeUs(3000);
        VerifyOrQuit(recScan.mScanDones.size() == 1);
        VerifyOrQuit(recScan.mScanDones[0].mNodeId == extScan);
        VerifyOrQuit(recScan.mScanDones[0].mMaxRssi == Radio::kRadioSensitivity);
        VerifyOrQuit(recScan.mScanDones[0].mDoneUs == 5000ULL);
    }

    {
        Core               nexus;
        ExternalRecorder   recScan{&nexus};
        ExternalNodeConfig cfg;
        uint32_t           extScan = kInvalidNodeId;

        SuccessOrQuit(nexus.SetStartTimeUs(NumericLimits<uint64_t>::kMax - 500ULL));
        cfg.mChannel = kTestChannel;
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, recScan.MakeCallbacks(), extScan));

        SuccessOrQuit(nexus.StartExternalNodeEnergyScan(extScan, kTestChannel, 1));
        nexus.AdvanceTimeUs(499);
        VerifyOrQuit(recScan.mScanDones.empty());

        nexus.AdvanceTimeUs(1);
        VerifyOrQuit(recScan.mScanDones.size() == 1);
        VerifyOrQuit(recScan.mScanDones[0].mDoneUs == NumericLimits<uint64_t>::kMax);
    }

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    {
        Core               nexus;
        ExternalRecorder   recProbe{&nexus};
        ExternalRecorder   recScan{&nexus};
        ExternalNodeConfig cfg;
        uint32_t           extProbe = kInvalidNodeId;
        uint32_t           extScan  = kInvalidNodeId;
        Node              &txNode   = nexus.CreateNode();
        int8_t             idleRssi;
        int8_t             busyRssi;
        int8_t             otherChRssi;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);
        SuccessOrQuit(otPlatRadioSetTransmitPower(&txNode.GetInstance(), 0));

        cfg.mX       = 5.0f;
        cfg.mChannel = kTestChannel;
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, recProbe.MakeCallbacks(), extProbe));
        cfg.mX = 6.0f;
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, recScan.MakeCallbacks(), extScan));

        idleRssi = nexus.SampleExternalNodeRssi(extProbe, kTestChannel);
        VerifyOrQuit(idleRssi == static_cast<int8_t>(RadioModel::kDefaultNoiseFloorDbm));

        SuccessOrQuit(nexus.StartExternalNodeEnergyScan(extScan, kTestChannel, 5));

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x52, false, false, 100);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 500));

        nexus.AdvanceTimeUs(1000);
        busyRssi    = nexus.SampleExternalNodeRssi(extProbe, kTestChannel);
        otherChRssi = nexus.SampleExternalNodeRssi(extProbe, kOtherChannel);
        VerifyOrQuit(busyRssi > idleRssi);
        VerifyOrQuit(otherChRssi == idleRssi);

        nexus.AdvanceTimeUs(5000);
        VerifyOrQuit(nexus.SampleExternalNodeRssi(extProbe, kTestChannel) == idleRssi);
        VerifyOrQuit(recScan.mScanDones.size() == 1);
        VerifyOrQuit(recScan.mScanDones[0].mMaxRssi > idleRssi);
    }
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
}

static void TestRadioImpairmentHookWithExternalNodes(void)
{
    Core                   nexus;
    ExternalRecorder       recA{&nexus};
    ExternalRecorder       recB{&nexus};
    ExternalNodeConfig     cfg;
    uint32_t               extA = kInvalidNodeId;
    uint32_t               extB = kInvalidNodeId;
    std::vector<uint8_t>   psdu = BuildDataFramePsdu(kTestPanId, kInProcShort, kExtShort, 0x71, true, 16);
    ExternalRadioTxRequest req;

    Log("---------------------------------------------------------------------------------------");
    Log("TestRadioImpairmentHookWithExternalNodes");

    cfg.mChannel = kTestChannel;
    cfg.mX       = 0.0f;
    SuccessOrQuit(nexus.RegisterExternalNode(cfg, recA.MakeCallbacks(), extA));

    cfg.mX        = 10.0f;
    recB.mAutoAck = true;
    SuccessOrQuit(nexus.RegisterExternalNode(cfg, recB.MakeCallbacks(), extB));

    req.mPsdu         = psdu.data();
    req.mLength       = static_cast<uint16_t>(psdu.size());
    req.mChannel      = kTestChannel;
    req.mTxPower      = 0;
    req.mAckRequested = true;

    nexus.SetRadioImpairmentHook(
        [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
            OT_UNUSED_VARIABLE(aPsdu);
            OT_UNUSED_VARIABLE(aContext);

            if (!aInfo.mIsAck)
            {
                aAction.mDrop = true;
            }
        });

    SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
    nexus.AdvanceTime(1);
    VerifyOrQuit(recB.mRxFrames.empty());
    VerifyOrQuit(recA.mTxDones.size() == 1);
    VerifyOrQuit(recA.mTxDones[0].mError == kErrorNoAck);

    nexus.SetRadioImpairmentHook(
        [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
            OT_UNUSED_VARIABLE(aContext);

            if (!aInfo.mIsAck)
            {
                aPsdu[aPsdu.size() - 3] ^= 0xff;
                aAction.mDelayUs          = 2000;
                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 3000;
            }
        });

    {
        uint64_t t0 = nexus.GetNowMicro64();

        recB.mRxFrames.clear();
        recA.mTxDones.clear();
        SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
        nexus.AdvanceTime(10);

        VerifyOrQuit(recB.mRxFrames.size() == 2);
        VerifyOrQuit(recB.mRxFrames[0].mDeliveredUs == t0 + 2000);
        VerifyOrQuit(recB.mRxFrames[1].mDeliveredUs == t0 + 5000);
        VerifyOrQuit(recB.mRxFrames[0].mPsdu[psdu.size() - 3] == static_cast<uint8_t>(psdu[psdu.size() - 3] ^ 0xff));
        VerifyOrQuit(recA.mTxDones.size() == 1);
        VerifyOrQuit(recA.mTxDones[0].mError == kErrorNoAck);
    }

    nexus.SetRadioImpairmentHook(
        [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
            OT_UNUSED_VARIABLE(aPsdu);
            OT_UNUSED_VARIABLE(aContext);

            if (!aInfo.mIsAck)
            {
                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 0;
            }
        });

    recB.mRxFrames.clear();
    recA.mTxDones.clear();
    SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
    nexus.AdvanceTime(1);
    VerifyOrQuit(recB.mRxFrames.size() == 2);
    VerifyOrQuit(recA.mTxDones.size() == 1);
    VerifyOrQuit(recA.mTxDones[0].mError == kErrorNone);
    VerifyOrQuit(recA.mTxDones[0].mHasAck);

    nexus.SetRadioImpairmentHook(
        [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
            OT_UNUSED_VARIABLE(aPsdu);
            OT_UNUSED_VARIABLE(aContext);

            if (aInfo.mIsAck)
            {
                aAction.mDrop = true;
            }
        });

    recB.mRxFrames.clear();
    recA.mTxDones.clear();
    SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
    nexus.AdvanceTime(1);
    VerifyOrQuit(recB.mRxFrames.size() == 1);
    VerifyOrQuit(recA.mTxDones.size() == 1);
    VerifyOrQuit(recA.mTxDones[0].mError == kErrorNoAck);

    {
        struct HookMutateRxCtx
        {
            Core    *mCore;
            uint32_t mRxId;
            int      mMode;
        } hookCtx = {&nexus, extB, 0};

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aPsdu);
                OT_UNUSED_VARIABLE(aAction);

                auto *c = static_cast<HookMutateRxCtx *>(aContext);

                if (!aInfo.mIsAck && (aInfo.mRxNodeId == c->mRxId))
                {
                    if (c->mMode == 0)
                    {
                        SuccessOrQuit(c->mCore->SetExternalNodeRadioState(c->mRxId, kTestChannel, 0, false));
                    }
                    else if (c->mMode == 1)
                    {
                        SuccessOrQuit(c->mCore->SetExternalNodeRadioState(c->mRxId, kOtherChannel, 0, true));
                    }
                    else
                    {
                        SuccessOrQuit(c->mCore->StartExternalNodeEnergyScan(c->mRxId, kTestChannel, 2));
                    }
                }
            },
            &hookCtx);

        for (int mode = 0; mode < 3; mode++)
        {
            hookCtx.mMode = mode;
            SuccessOrQuit(nexus.SetExternalNodeRadioState(extB, kTestChannel, 0, true));
            recB.mRxFrames.clear();
            recA.mTxDones.clear();
            SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
            nexus.AdvanceTime(5);

            VerifyOrQuit(recB.mRxFrames.empty());
            VerifyOrQuit(recA.mTxDones.size() == 1);
            VerifyOrQuit(recA.mTxDones[0].mError == kErrorNoAck);
        }

        SuccessOrQuit(nexus.SetExternalNodeRadioState(extB, kTestChannel, 0, true));
    }

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    {
        Node    &inProc = nexus.CreateNode();
        uint64_t txNoAckBefore;

        inProc.SetPosition(5.0f, 0.0f, 0.0f);
        SetupRawRadioNode(inProc, kTestPanId, kInProcShort, kTestChannel);

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aPsdu);
                OT_UNUSED_VARIABLE(aContext);

                if (aInfo.mIsAck)
                {
                    aAction.mDrop = true;
                }
            });

        txNoAckBefore = (nexus.GetKpiTracker().GetNodeKpi(inProc.GetId()) != nullptr)
                            ? nexus.GetKpiTracker().GetNodeKpi(inProc.GetId())->mTxNoAck
                            : 0;
        recB.mRxFrames.clear();
        PrepareScheduledDataFrame(inProc, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x72, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&inProc.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(2);

        VerifyOrQuit(recB.mRxFrames.size() == 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(inProc.GetId())->mTxNoAck == txNoAckBefore + 1);
    }
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

    nexus.SetRadioImpairmentHook(nullptr);
}

static void TestLifecycleAndReentrancy(void)
{
    Log("---------------------------------------------------------------------------------------");
    Log("TestLifecycleAndReentrancy");

    {
        Core                   nexus;
        ExternalRecorder       recA{&nexus};
        ExternalRecorder       recB{&nexus};
        ExternalNodeConfig     cfg;
        uint32_t               extA = kInvalidNodeId;
        uint32_t               extB = kInvalidNodeId;
        std::vector<uint8_t>   psdu = BuildDataFramePsdu(kTestPanId, kInProcShort, kExtShort, 0x81, false, 40);
        ExternalRadioTxRequest req;

        cfg.mChannel = kTestChannel;
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, recA.MakeCallbacks(), extA));
        cfg.mX = 5.0f;
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, recB.MakeCallbacks(), extB));

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPsdu);
                OT_UNUSED_VARIABLE(aContext);
                aAction.mDelayUs = 10000;
            });

        req.mPsdu         = psdu.data();
        req.mLength       = static_cast<uint16_t>(psdu.size());
        req.mChannel      = kTestChannel;
        req.mAckRequested = false;

        SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
        nexus.AdvanceTime(1);

        SuccessOrQuit(nexus.StartExternalNodeEnergyScan(extB, kTestChannel, 20));
        SuccessOrQuit(nexus.SetExternalNodePowered(extB, false));
        SuccessOrQuit(nexus.SetExternalNodePowered(extB, true));
        nexus.AdvanceTime(30);

        VerifyOrQuit(recB.mRxFrames.empty());
        VerifyOrQuit(recB.mScanDones.empty());

        recA.mTxDones.clear();
        SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
        SuccessOrQuit(nexus.UnregisterExternalNode(extA));
        nexus.AdvanceTime(10);
        VerifyOrQuit(recA.mTxDones.empty());

        {
            uint32_t newExtId = kInvalidNodeId;

            nexus.Reset();
            VerifyOrQuit(!nexus.HasExternalNode(extB));
            VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 0);

            SuccessOrQuit(nexus.RegisterExternalNode(cfg, recA.MakeCallbacks(), newExtId));
            VerifyOrQuit(newExtId == 0);
        }
    }

    {
        struct ReentrantCtx
        {
            Core                *mCore              = nullptr;
            uint32_t             mOtherId           = kInvalidNodeId;
            bool                 mUnregSelf         = false;
            bool                 mUnregOther        = false;
            bool                 mPowerOffSelf      = false;
            bool                 mPowerCycleSelf    = false;
            bool                 mPowerCycleOtherTx = false;
            bool                 mPowerCycleInProc  = false;
            bool                 mChainTx           = false;
            uint32_t             mRxCount           = 0;
            uint32_t             mTxDoneCount       = 0;
            uint32_t             mScanDoneCount     = 0;
            Error                mLastTxError       = kErrorFailed;
            bool                 mLastTxHasAck      = false;
            std::vector<uint8_t> mChainPsdu;
        };

        auto makeCallbacks = [](ReentrantCtx &aCtx) {
            ExternalNodeCallbacks cb;

            cb.mContext   = &aCtx;
            cb.mOnRadioRx = [](uint32_t aNodeId, const ExternalRadioRxFrame &aRxFrame, ExternalRadioAck &aOutAck,
                               void *aContext) {
                auto *ctx = static_cast<ReentrantCtx *>(aContext);

                ctx->mRxCount++;
                if (aRxFrame.mLength >= 3)
                {
                    ExternalRecorder::BuildImmAck(aRxFrame.mPsdu[2], aOutAck);
                }

                if (ctx->mUnregSelf)
                {
                    SuccessOrQuit(ctx->mCore->UnregisterExternalNode(aNodeId));
                }
                else if (ctx->mPowerOffSelf)
                {
                    SuccessOrQuit(ctx->mCore->SetExternalNodePowered(aNodeId, false));
                }
                else if (ctx->mPowerCycleSelf)
                {
                    ctx->mPowerCycleSelf = false;
                    SuccessOrQuit(ctx->mCore->SetExternalNodePowered(aNodeId, false));
                    SuccessOrQuit(ctx->mCore->SetExternalNodePowered(aNodeId, true));
                }

                if (ctx->mUnregOther && (ctx->mOtherId != kInvalidNodeId))
                {
                    SuccessOrQuit(ctx->mCore->UnregisterExternalNode(ctx->mOtherId));
                }
                else if (ctx->mPowerCycleOtherTx && (ctx->mOtherId != kInvalidNodeId))
                {
                    ExternalRadioTxRequest resubmitReq;

                    ctx->mPowerCycleOtherTx   = false;
                    resubmitReq.mPsdu         = ctx->mChainPsdu.data();
                    resubmitReq.mLength       = static_cast<uint16_t>(ctx->mChainPsdu.size());
                    resubmitReq.mChannel      = kTestChannel;
                    resubmitReq.mTxPower      = 0;
                    resubmitReq.mAckRequested = true;

                    SuccessOrQuit(ctx->mCore->SetExternalNodePowered(ctx->mOtherId, false));
                    SuccessOrQuit(ctx->mCore->SetExternalNodePowered(ctx->mOtherId, true));
                    SuccessOrQuit(ctx->mCore->SubmitExternalRadioTx(ctx->mOtherId, resubmitReq));
                }
                else if (ctx->mPowerCycleInProc && (ctx->mOtherId != kInvalidNodeId))
                {
                    ctx->mPowerCycleInProc = false;
                    SuccessOrQuit(ctx->mCore->SetNodePowered(ctx->mOtherId, false));
                    SuccessOrQuit(ctx->mCore->SetNodePowered(ctx->mOtherId, true));
                }
            };
            cb.mOnRadioTxDone = [](uint32_t aNodeId, const ExternalRadioAck *aAck, Error aError, void *aContext) {
                auto *ctx = static_cast<ReentrantCtx *>(aContext);

                ctx->mTxDoneCount++;
                ctx->mLastTxError  = aError;
                ctx->mLastTxHasAck = (aAck != nullptr);
                if (ctx->mChainTx)
                {
                    ExternalRadioTxRequest chainReq;

                    ctx->mChainTx     = false;
                    chainReq.mPsdu    = ctx->mChainPsdu.data();
                    chainReq.mLength  = static_cast<uint16_t>(ctx->mChainPsdu.size());
                    chainReq.mChannel = kTestChannel;
                    chainReq.mTxPower = 0;
                    SuccessOrQuit(ctx->mCore->SubmitExternalRadioTx(aNodeId, chainReq));
                }
                else if (ctx->mUnregSelf)
                {
                    SuccessOrQuit(ctx->mCore->UnregisterExternalNode(aNodeId));
                }
            };
            cb.mOnEnergyScanDone = [](uint32_t aNodeId, int8_t aMaxRssi, void *aContext) {
                OT_UNUSED_VARIABLE(aMaxRssi);

                auto *ctx = static_cast<ReentrantCtx *>(aContext);

                ctx->mScanDoneCount++;
                if (ctx->mUnregSelf)
                {
                    SuccessOrQuit(ctx->mCore->UnregisterExternalNode(aNodeId));
                }
            };

            return cb;
        };

        Core                 nexus;
        ExternalNodeConfig   cfg;
        std::vector<uint8_t> psdu = BuildDataFramePsdu(kTestPanId, kInProcShort, kExtShort, 0x91, true, 12);

        cfg.mChannel = kTestChannel;

        {
            ReentrantCtx           txCtx;
            ReentrantCtx           rxCtx;
            uint32_t               txId = kInvalidNodeId;
            uint32_t               rxId = kInvalidNodeId;
            ExternalRadioTxRequest req;

            txCtx.mCore      = &nexus;
            txCtx.mChainTx   = true;
            txCtx.mUnregSelf = true;
            txCtx.mChainPsdu = psdu;

            rxCtx.mCore      = &nexus;
            rxCtx.mUnregSelf = true;

            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(txCtx), txId));
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(rxCtx), rxId));

            req.mPsdu         = psdu.data();
            req.mLength       = static_cast<uint16_t>(psdu.size());
            req.mChannel      = kTestChannel;
            req.mAckRequested = true;

            SuccessOrQuit(nexus.SubmitExternalRadioTx(txId, req));
            nexus.AdvanceTime(2);

            VerifyOrQuit(rxCtx.mRxCount == 1);
            VerifyOrQuit(!nexus.HasExternalNode(rxId));
            VerifyOrQuit(txCtx.mTxDoneCount == 2);
            VerifyOrQuit(!nexus.HasExternalNode(txId));
        }

        {
            ReentrantCtx           txCtx;
            ReentrantCtx           rxCtx;
            uint32_t               txId = kInvalidNodeId;
            uint32_t               rxId = kInvalidNodeId;
            ExternalRadioTxRequest req;

            nexus.Reset();
            txCtx.mCore = &nexus;
            rxCtx.mCore = &nexus;

            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(txCtx), txId));
            rxCtx.mOtherId    = txId;
            rxCtx.mUnregOther = true;
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(rxCtx), rxId));

            req.mPsdu         = psdu.data();
            req.mLength       = static_cast<uint16_t>(psdu.size());
            req.mChannel      = kTestChannel;
            req.mAckRequested = true;

            SuccessOrQuit(nexus.SubmitExternalRadioTx(txId, req));
            nexus.AdvanceTime(2);

            VerifyOrQuit(rxCtx.mRxCount == 1);
            VerifyOrQuit(!nexus.HasExternalNode(txId));
            VerifyOrQuit(txCtx.mTxDoneCount == 0);
        }

        {
            ReentrantCtx           txCtx;
            ReentrantCtx           rxCtx;
            uint32_t               txId = kInvalidNodeId;
            uint32_t               rxId = kInvalidNodeId;
            ExternalRadioTxRequest req;

            nexus.Reset();
            txCtx.mCore              = &nexus;
            rxCtx.mCore              = &nexus;
            rxCtx.mPowerCycleOtherTx = true;
            rxCtx.mChainPsdu         = psdu;

            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(txCtx), txId));
            rxCtx.mOtherId = txId;
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(rxCtx), rxId));

            req.mPsdu         = psdu.data();
            req.mLength       = static_cast<uint16_t>(psdu.size());
            req.mChannel      = kTestChannel;
            req.mAckRequested = false;

            SuccessOrQuit(nexus.SubmitExternalRadioTx(txId, req));
            nexus.AdvanceTime(2);

            VerifyOrQuit(rxCtx.mRxCount == 2);
            VerifyOrQuit(txCtx.mTxDoneCount == 1);
            VerifyOrQuit(txCtx.mLastTxError == kErrorNone);
            VerifyOrQuit(txCtx.mLastTxHasAck);
        }

        {
            ReentrantCtx           txCtx;
            ReentrantCtx           rxCtx;
            uint32_t               txId = kInvalidNodeId;
            uint32_t               rxId = kInvalidNodeId;
            ExternalRadioTxRequest req;

            nexus.Reset();
            txCtx.mCore           = &nexus;
            rxCtx.mCore           = &nexus;
            rxCtx.mPowerCycleSelf = true;

            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    OT_UNUSED_VARIABLE(aPsdu);
                    OT_UNUSED_VARIABLE(aContext);

                    if (!aInfo.mIsAck)
                    {
                        aAction.mDuplicate        = true;
                        aAction.mDuplicateDelayUs = 0;
                    }
                });

            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(txCtx), txId));
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(rxCtx), rxId));

            req.mPsdu         = psdu.data();
            req.mLength       = static_cast<uint16_t>(psdu.size());
            req.mChannel      = kTestChannel;
            req.mAckRequested = true;

            SuccessOrQuit(nexus.SubmitExternalRadioTx(txId, req));
            nexus.AdvanceTime(2);

            VerifyOrQuit(rxCtx.mRxCount == 1);
            VerifyOrQuit(txCtx.mTxDoneCount == 1);
            VerifyOrQuit(txCtx.mLastTxError == kErrorNoAck);
            VerifyOrQuit(!txCtx.mLastTxHasAck);

            nexus.SetRadioImpairmentHook(nullptr);
        }

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
        {
            ReentrantCtx rxCtx;
            uint32_t     rxId = kInvalidNodeId;
            Node        *inProc;

            nexus.Reset();
            inProc = &nexus.CreateNode();
            SetupRawRadioNode(*inProc, kTestPanId, kInProcShort, kTestChannel);

            rxCtx.mCore             = &nexus;
            rxCtx.mOtherId          = inProc->GetId();
            rxCtx.mPowerCycleInProc = true;
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(rxCtx), rxId));

            PrepareScheduledDataFrame(*inProc, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x92, true, false,
                                      16);
            SuccessOrQuit(otPlatRadioScheduleTx(&inProc->GetInstance(), nexus.GetNowMicro64() + 100));
            nexus.AdvanceTime(2);

            VerifyOrQuit(rxCtx.mRxCount == 1);
            VerifyOrQuit(inProc->mRadio.mState == Radio::kStateSleep);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(inProc->GetId())->mTxAcked == 0);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(inProc->GetId())->mTxNoAck == 0);
        }
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

        {
            ReentrantCtx           txCtx;
            ReentrantCtx           rxCtx;
            ReentrantCtx           scanCtx;
            uint32_t               txId   = kInvalidNodeId;
            uint32_t               rxId   = kInvalidNodeId;
            uint32_t               scanId = kInvalidNodeId;
            ExternalRadioTxRequest req;

            nexus.Reset();

            txCtx.mCore         = &nexus;
            rxCtx.mCore         = &nexus;
            rxCtx.mPowerOffSelf = true;
            scanCtx.mCore       = &nexus;
            scanCtx.mUnregSelf  = true;

            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(txCtx), txId));
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(rxCtx), rxId));
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(scanCtx), scanId));

            req.mPsdu         = psdu.data();
            req.mLength       = static_cast<uint16_t>(psdu.size());
            req.mChannel      = kTestChannel;
            req.mAckRequested = true;

            SuccessOrQuit(nexus.SubmitExternalRadioTx(txId, req));
            SuccessOrQuit(nexus.StartExternalNodeEnergyScan(scanId, kTestChannel, 2));
            nexus.AdvanceTime(5);

            VerifyOrQuit(rxCtx.mRxCount == 1);
            VerifyOrQuit(txCtx.mTxDoneCount == 1);
            VerifyOrQuit(txCtx.mLastTxError == kErrorNoAck);
            VerifyOrQuit(scanCtx.mScanDoneCount == 1);
            VerifyOrQuit(!nexus.HasExternalNode(scanId));
        }

        for (int unregOnAck = 0; unregOnAck < 2; unregOnAck++)
        {
            TestObserver           observer;
            ReentrantCtx           txCtx;
            ExternalRecorder       rxRec{&nexus};
            uint32_t               txId       = kInvalidNodeId;
            uint32_t               rxId       = kInvalidNodeId;
            uint32_t               ackHookCnt = 0;
            ExternalRadioTxRequest req;

            nexus.Reset();
            txCtx.mCore    = &nexus;
            rxRec.mAutoAck = true;

            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(txCtx), txId));
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, rxRec.MakeCallbacks(), rxId));

            observer.mCore                     = &nexus;
            observer.mUnregisterOnPacketNodeId = txId;
            observer.mUnregisterOnAck          = (unregOnAck != 0);
            nexus.AddObserver(observer);

            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    OT_UNUSED_VARIABLE(aPsdu);
                    OT_UNUSED_VARIABLE(aAction);

                    if (aInfo.mIsAck)
                    {
                        (*static_cast<uint32_t *>(aContext))++;
                    }
                },
                &ackHookCnt);

            req.mPsdu         = psdu.data();
            req.mLength       = static_cast<uint16_t>(psdu.size());
            req.mChannel      = kTestChannel;
            req.mAckRequested = true;

            SuccessOrQuit(nexus.SubmitExternalRadioTx(txId, req));
            nexus.AdvanceTime(2);

            VerifyOrQuit(!nexus.HasExternalNode(txId));
            VerifyOrQuit(txCtx.mTxDoneCount == 0);
            VerifyOrQuit(ackHookCnt == 0);
            VerifyOrQuit((unregOnAck == 0) ? rxRec.mRxFrames.empty() : (rxRec.mRxFrames.size() == 1));

            nexus.SetRadioImpairmentHook(nullptr);
            nexus.RemoveObserver(observer);
        }

        {
            struct SiblingPowerCycleCtx
            {
                Core    *mCore      = nullptr;
                uint32_t mAckNodeId = kInvalidNodeId;
                uint32_t mRxCount   = 0;
            } siblingCtx;

            ReentrantCtx           txCtx;
            ExternalRecorder       ackRec{&nexus};
            ExternalNodeCallbacks  siblingCb;
            uint32_t               txId     = kInvalidNodeId;
            uint32_t               rxIds[2] = {kInvalidNodeId, kInvalidNodeId};
            ExternalRadioTxRequest req;

            nexus.Reset();
            txCtx.mCore          = &nexus;
            ackRec.mAutoAck      = true;
            siblingCtx.mCore     = &nexus;
            siblingCb.mContext   = &siblingCtx;
            siblingCb.mOnRadioRx = [](uint32_t aNodeId, const ExternalRadioRxFrame &aRxFrame, ExternalRadioAck &aOutAck,
                                      void *aContext) {
                OT_UNUSED_VARIABLE(aNodeId);
                OT_UNUSED_VARIABLE(aRxFrame);
                OT_UNUSED_VARIABLE(aOutAck);

                auto *c = static_cast<SiblingPowerCycleCtx *>(aContext);

                c->mRxCount++;
                SuccessOrQuit(c->mCore->SetExternalNodePowered(c->mAckNodeId, false));
                SuccessOrQuit(c->mCore->SetExternalNodePowered(c->mAckNodeId, true));
            };

            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(txCtx), txId));
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, ackRec.MakeCallbacks(), rxIds[0]));
            siblingCtx.mAckNodeId = rxIds[0];
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, siblingCb, rxIds[1]));

            req.mPsdu         = psdu.data();
            req.mLength       = static_cast<uint16_t>(psdu.size());
            req.mChannel      = kTestChannel;
            req.mAckRequested = true;

            SuccessOrQuit(nexus.SubmitExternalRadioTx(txId, req));
            nexus.AdvanceTime(2);

            VerifyOrQuit(ackRec.mRxFrames.size() == 1);
            VerifyOrQuit(siblingCtx.mRxCount == 1);
            VerifyOrQuit(txCtx.mTxDoneCount == 1);
            VerifyOrQuit(txCtx.mLastTxError == kErrorNoAck);
            VerifyOrQuit(!txCtx.mLastTxHasAck);
        }
    }
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestRegistrationAndErrors();
    ot::Nexus::TestRegisterExternalNodeWithId();
    ot::Nexus::TestInstantRadioExternalAndHybrid();
    ot::Nexus::TestRssiAndEnergyScan();
    ot::Nexus::TestRadioImpairmentHookWithExternalNodes();
    ot::Nexus::TestLifecycleAndReentrancy();
    printf("All tests passed\n");
    return 0;
}
