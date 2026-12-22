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

#include "common/encoding.hpp"
#include "common/numeric_limits.hpp"
#include "lib/pcapng/pcapng.hpp"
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
static constexpr uint8_t           kCustomProto  = 253;
static constexpr uint16_t          kEchoId       = 0x4321;
static constexpr uint16_t          kEchoSeq      = 0x0007;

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

        if ((mCore != nullptr) && (mPowerOffNodeOnPacketId != kInvalidNodeId) && (aEvent.mIsAck == mPowerOffOnAck))
        {
            uint32_t targetId = mPowerOffNodeOnPacketId;

            mPowerOffNodeOnPacketId = kInvalidNodeId;
            SuccessOrQuit(mCore->SetNodePowered(targetId, false));
        }
    }

    void OnClearEvents(void) override { mClearCount++; }

    void OnHeartbeat(uint64_t aTimestampUs) override { OT_UNUSED_VARIABLE(aTimestampUs); }

    void DumpState(void) override {}

    bool IsConnected(void) const override { return true; }

    Core                            *mCore                     = nullptr;
    uint32_t                         mUnregisterOnPacketNodeId = kInvalidNodeId;
    bool                             mUnregisterOnAck          = false;
    uint32_t                         mPowerOffNodeOnPacketId   = kInvalidNodeId;
    bool                             mPowerOffOnAck            = false;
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

struct RecordedInfraIfRx
{
    uint32_t             mNodeId      = kInvalidNodeId;
    uint64_t             mDeliveredUs = 0;
    std::vector<uint8_t> mPacket;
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
        cb.mOnInfraIfRx      = HandleInfraIfRx;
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

    static void BuildEnhAck(const ExternalRadioRxFrame &aRxFrame, ExternalRadioAck &aOutAck)
    {
        Radio::Frame rxFrame;
        Radio::Frame ackFrame;
        uint8_t      ackIeData[OT_ACK_IE_MAX_SIZE];
        uint8_t      ackIeDataLength = 0;

        VerifyOrQuit((aRxFrame.mPsdu != nullptr) && (aRxFrame.mLength <= Radio::kMaxFrameSize));
        rxFrame.mLength  = aRxFrame.mLength;
        rxFrame.mChannel = aRxFrame.mChannel;
        memcpy(rxFrame.mPsdu, aRxFrame.mPsdu, aRxFrame.mLength);

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
        ackIeDataLength += otMacFrameGenerateCslIeTemplate(ackIeData + ackIeDataLength);
#endif
#if OPENTHREAD_CONFIG_MLE_LINK_METRICS_SUBJECT_ENABLE
        {
            static const uint8_t kMetricsData[2] = {0xaa, 0xbb};

            ackIeDataLength +=
                otMacFrameGenerateEnhAckProbingIe(ackIeData + ackIeDataLength, kMetricsData, sizeof(kMetricsData));
        }
#endif

        SuccessOrQuit(ackFrame.GenerateEnhAck(
            static_cast<const Mac::RxFrame &>(static_cast<const Mac::Frame &>(rxFrame)),
            /* aIsFramePending */ false, (ackIeDataLength > 0) ? ackIeData : nullptr, ackIeDataLength));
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

        if (self->mAutoEnhAck && (aRxFrame.mLength >= 3) && ((aRxFrame.mPsdu[0] & 0x20) != 0))
        {
            BuildEnhAck(aRxFrame, aOutAck);
        }
        else if (self->mAutoAck && (aRxFrame.mLength >= 3) && ((aRxFrame.mPsdu[0] & 0x20) != 0))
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

    static void HandleInfraIfRx(uint32_t aNodeId, const uint8_t *aBytes, uint16_t aLength, void *aContext)
    {
        ExternalRecorder *self = static_cast<ExternalRecorder *>(aContext);
        RecordedInfraIfRx rec;

        rec.mNodeId      = aNodeId;
        rec.mDeliveredUs = (self->mCore != nullptr) ? self->mCore->GetNowMicro64() : 0;

        if ((aBytes != nullptr) && (aLength > 0))
        {
            rec.mPacket.assign(aBytes, aBytes + aLength);
        }

        self->mInfraRxs.push_back(std::move(rec));
    }

    Core                          *mCore       = nullptr;
    bool                           mAutoAck    = false;
    bool                           mAutoEnhAck = false;
    std::vector<RecordedRxFrame>   mRxFrames;
    std::vector<RecordedTxDone>    mTxDones;
    std::vector<RecordedScanDone>  mScanDones;
    std::vector<RecordedInfraIfRx> mInfraRxs;
};

static uint16_t ComputeIp6Checksum(const Ip6::Address &aSource,
                                   const Ip6::Address &aDestination,
                                   uint8_t             aNextHeader,
                                   const uint8_t      *aPayload,
                                   uint16_t            aPayloadLen)
{
    uint32_t sum = 0;

    auto addBytes = [&sum](const uint8_t *aData, uint16_t aLen) {
        uint16_t i = 0;

        for (; (i + 1) < aLen; i += 2)
        {
            sum += (static_cast<uint32_t>(aData[i]) << 8) | aData[i + 1];
        }

        if (i < aLen)
        {
            sum += static_cast<uint32_t>(aData[i]) << 8;
        }
    };

    addBytes(aSource.GetBytes(), sizeof(Ip6::Address));
    addBytes(aDestination.GetBytes(), sizeof(Ip6::Address));
    sum += aPayloadLen;
    sum += aNextHeader;
    addBytes(aPayload, aPayloadLen);

    while ((sum >> 16) != 0)
    {
        sum = (sum & 0xffffu) + (sum >> 16);
    }

    return static_cast<uint16_t>(~sum);
}

static std::vector<uint8_t> BuildRawIp6Packet(const Ip6::Address &aSource,
                                              const Ip6::Address &aDestination,
                                              uint8_t             aNextHeader,
                                              const uint8_t      *aPayload,
                                              uint16_t            aPayloadLen,
                                              uint8_t             aHopLimit = 64)
{
    Ip6::Header          ip6Header;
    std::vector<uint8_t> packet(sizeof(Ip6::Header) + aPayloadLen);

    ip6Header.Clear();
    ip6Header.InitVersionTrafficClassFlow();
    ip6Header.SetPayloadLength(aPayloadLen);
    ip6Header.SetNextHeader(aNextHeader);
    ip6Header.SetHopLimit(aHopLimit);
    ip6Header.SetSource(aSource);
    ip6Header.SetDestination(aDestination);

    memcpy(packet.data(), &ip6Header, sizeof(ip6Header));

    if (aPayloadLen > 0)
    {
        memcpy(packet.data() + sizeof(ip6Header), aPayload, aPayloadLen);
    }

    return packet;
}

static std::vector<uint8_t> BuildIcmp6EchoRequest(const Ip6::Address &aSource,
                                                  const Ip6::Address &aDestination,
                                                  uint16_t            aId,
                                                  uint16_t            aSeq,
                                                  uint16_t            aDataLen = 8)
{
    std::vector<uint8_t> icmp(8 + aDataLen, 0);
    uint16_t             checksum;

    icmp[0] = Ip6::Icmp6Header::kTypeEchoRequest;
    icmp[1] = 0;
    BigEndian::WriteUint16(aId, &icmp[4]);
    BigEndian::WriteUint16(aSeq, &icmp[6]);

    for (uint16_t i = 0; i < aDataLen; i++)
    {
        icmp[8 + i] = static_cast<uint8_t>(0xa0 + i);
    }

    checksum =
        ComputeIp6Checksum(aSource, aDestination, Ip6::kProtoIcmp6, icmp.data(), static_cast<uint16_t>(icmp.size()));
    BigEndian::WriteUint16(checksum, &icmp[2]);

    return BuildRawIp6Packet(aSource, aDestination, Ip6::kProtoIcmp6, icmp.data(), static_cast<uint16_t>(icmp.size()));
}

#ifndef __EMSCRIPTEN__
struct ParsedEthernetFrame
{
    uint8_t              mDstMac[Pcapng::EthernetHeader::kAddressSize] = {};
    uint8_t              mSrcMac[Pcapng::EthernetHeader::kAddressSize] = {};
    uint16_t             mEtherType                                    = 0;
    uint64_t             mTimestampUs                                  = 0;
    std::vector<uint8_t> mPayload;
};

static void ReadEthernetPcapFrames(const char *aFilename, std::vector<ParsedEthernetFrame> &aFrames)
{
    static constexpr uint32_t kBlockTypeSectionHeader        = 0x0a0d0d0a;
    static constexpr uint32_t kBlockTypeInterfaceDescription = 0x00000001;
    static constexpr uint32_t kBlockTypeEnhancedPacket       = 0x00000006;
    static constexpr uint32_t kInterfaceIdEthernet           = 1;

    FILE   *file;
    uint8_t shb[Pcapng::Encoder::kSectionHeaderBlockSize];
    uint8_t blockHeader[8];

    aFrames.clear();
    file = fopen(aFilename, "rb");
    VerifyOrQuit(file != nullptr);

    VerifyOrQuit(fread(shb, 1, sizeof(shb), file) == sizeof(shb));
    VerifyOrQuit(LittleEndian::ReadUint32(shb) == kBlockTypeSectionHeader);

    for (;;)
    {
        size_t   bytesRead = fread(blockHeader, 1, sizeof(blockHeader), file);
        uint32_t blockType;
        uint32_t blockLength;
        uint32_t bodyLength;
        uint8_t  trailer[4];

        if (bytesRead == 0)
        {
            break;
        }

        VerifyOrQuit(bytesRead == sizeof(blockHeader));

        blockType   = LittleEndian::ReadUint32(blockHeader);
        blockLength = LittleEndian::ReadUint32(blockHeader + 4);
        VerifyOrQuit((blockLength >= 12) && (blockLength <= Pcapng::Encoder::kMaxEthernetFrameBlockSize) &&
                     ((blockLength % sizeof(uint32_t)) == 0));

        bodyLength = blockLength - sizeof(blockHeader) - sizeof(trailer);

        if (blockType == kBlockTypeEnhancedPacket)
        {
            std::vector<uint8_t> body(bodyLength);
            uint32_t             interfaceId;

            VerifyOrQuit(bodyLength >= 20);
            VerifyOrQuit(fread(body.data(), 1, bodyLength, file) == bodyLength);

            interfaceId = LittleEndian::ReadUint32(body.data());

            if (interfaceId == kInterfaceIdEthernet)
            {
                uint64_t            tsHigh = LittleEndian::ReadUint32(body.data() + 4);
                uint64_t            tsLow  = LittleEndian::ReadUint32(body.data() + 8);
                uint32_t            capLen = LittleEndian::ReadUint32(body.data() + 12);
                const uint8_t      *pkt    = body.data() + 20;
                ParsedEthernetFrame frame;

                VerifyOrQuit((capLen >= Pcapng::Encoder::kEthernetHeaderSize) && ((20u + capLen) <= bodyLength));

                memcpy(frame.mDstMac, pkt, sizeof(frame.mDstMac));
                memcpy(frame.mSrcMac, pkt + 6, sizeof(frame.mSrcMac));
                frame.mEtherType   = BigEndian::ReadUint16(pkt + 12);
                frame.mTimestampUs = (tsHigh << 32) | tsLow;
                frame.mPayload.assign(pkt + Pcapng::Encoder::kEthernetHeaderSize, pkt + capLen);

                aFrames.push_back(std::move(frame));
            }
        }
        else if (blockType == kBlockTypeInterfaceDescription)
        {
            VerifyOrQuit(fseek(file, static_cast<long>(bodyLength), SEEK_CUR) == 0);
        }
        else
        {
            VerifyOrQuit(false);
        }

        VerifyOrQuit(fread(trailer, 1, sizeof(trailer), file) == sizeof(trailer));
        VerifyOrQuit(LittleEndian::ReadUint32(trailer) == blockLength);
    }

    VerifyOrQuit(fclose(file) == 0);
}
#endif // !__EMSCRIPTEN__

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

struct TimedPhaseProbe
{
    Node               *mNode          = nullptr;
    Core               *mCore          = nullptr;
    uint32_t            mProbeExtId    = kInvalidNodeId;
    uint32_t            mAckExtId      = kInvalidNodeId;
    uint8_t             mChannel       = kTestChannel;
    Radio::TimedTxPhase mObservedPhase = Radio::kTimedTxIdle;
    bool                mAckIsExternal = false;
    int8_t              mSampledRssi   = OT_RADIO_RSSI_INVALID;
    Error               mAckScanError  = kErrorFailed;
    bool                mFired         = false;
};

static void HandleTimedPhaseProbe(void *aContext)
{
    TimedPhaseProbe *probe = static_cast<TimedPhaseProbe *>(aContext);

    probe->mFired         = true;
    probe->mObservedPhase = probe->mNode->mRadio.mTimedTx.mPhase;
    probe->mAckIsExternal = probe->mNode->mRadio.mTimedTx.mAckIsExternal;

    if ((probe->mCore != nullptr) && (probe->mProbeExtId != kInvalidNodeId))
    {
        probe->mSampledRssi = probe->mCore->SampleExternalNodeRssi(probe->mProbeExtId, probe->mChannel);
    }

    if ((probe->mCore != nullptr) && (probe->mAckExtId != kInvalidNodeId))
    {
        probe->mAckScanError = probe->mCore->StartExternalNodeEnergyScan(probe->mAckExtId, probe->mChannel, 1);
    }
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

static void TestExternalInfraIfConfigAndErrors(void)
{
    Core                 nexus;
    Node                &inProc = nexus.CreateNode();
    ExternalRecorder     recA{&nexus};
    ExternalRecorder     recB{&nexus};
    ExternalNodeConfig   cfg;
    uint32_t             extA = kInvalidNodeId;
    uint32_t             extB = kInvalidNodeId;
    Ip6::Address         addrA;
    Ip6::Address         addrB;
    uint8_t              payload[4] = {0x10, 0x20, 0x30, 0x40};
    std::vector<uint8_t> rawPkt;

    Log("---------------------------------------------------------------------------------------");
    Log("TestExternalInfraIfConfigAndErrors");

    VerifyOrQuit(!cfg.mInfraIfEnabled);

    SuccessOrQuit(addrA.FromString("fe80::1"));
    SuccessOrQuit(addrB.FromString("fe80::2"));
    rawPkt = BuildRawIp6Packet(addrA, addrB, kCustomProto, payload, sizeof(payload));

    cfg.mChannel = kTestChannel;
    SuccessOrQuit(nexus.RegisterExternalNode(cfg, recA.MakeCallbacks(), extA));

    cfg.mInfraIfEnabled = true;
    SuccessOrQuit(nexus.RegisterExternalNode(cfg, recB.MakeCallbacks(), extB));

    VerifyOrQuit(nexus.SetExternalNodeInfraIfEnabled(999, true) == kErrorNotFound);
    VerifyOrQuit(nexus.SetExternalNodeInfraIfEnabled(inProc.GetId(), true) == kErrorNotFound);
    VerifyOrQuit(nexus.SubmitExternalInfraIfPacket(999, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())) ==
                 kErrorNotFound);
    VerifyOrQuit(nexus.SubmitExternalInfraIfPacket(inProc.GetId(), rawPkt.data(),
                                                   static_cast<uint16_t>(rawPkt.size())) == kErrorNotFound);

    VerifyOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())) ==
                 kErrorInvalidState);

    SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extA, false));
    SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extA, true));
    SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extA, true));

    VerifyOrQuit(nexus.SubmitExternalInfraIfPacket(extA, nullptr, static_cast<uint16_t>(rawPkt.size())) ==
                 kErrorInvalidArgs);
    VerifyOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), 0) == kErrorInvalidArgs);
    VerifyOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), sizeof(Ip6::Header) - 1) == kErrorInvalidArgs);

    {
        std::vector<uint8_t> badVersion = rawPkt;

        badVersion[0] = 0x45;
        VerifyOrQuit(nexus.SubmitExternalInfraIfPacket(extA, badVersion.data(),
                                                       static_cast<uint16_t>(badVersion.size())) == kErrorInvalidArgs);
    }

    SuccessOrQuit(nexus.SetExternalNodePowered(extA, false));
    VerifyOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())) ==
                 kErrorInvalidState);

    SuccessOrQuit(nexus.SetExternalNodePowered(extA, true));
    SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
    SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extA, false));
    nexus.AdvanceTime(5);
    VerifyOrQuit(recB.mInfraRxs.empty());

    SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extA, true));
    SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
    SuccessOrQuit(nexus.SetExternalNodePowered(extA, false));
    nexus.AdvanceTime(5);
    VerifyOrQuit(recB.mInfraRxs.empty());

    SuccessOrQuit(nexus.SetExternalNodePowered(extA, true));
    SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
    nexus.AdvanceTime(0);
    VerifyOrQuit(recB.mInfraRxs.size() == 1);
    VerifyOrQuit(recB.mInfraRxs[0].mPacket == rawPkt);

    recB.mInfraRxs.clear();
    SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
    SuccessOrQuit(nexus.UnregisterExternalNode(extA));
    nexus.AdvanceTime(5);
    VerifyOrQuit(recB.mInfraRxs.empty());

    {
        ExternalRecorder   recOff{&nexus};
        ExternalNodeConfig offCfg;
        uint32_t           extOff = kInvalidNodeId;

        offCfg.mChannel        = kTestChannel;
        offCfg.mPowered        = false;
        offCfg.mInfraIfEnabled = true;
        SuccessOrQuit(nexus.RegisterExternalNode(offCfg, recOff.MakeCallbacks(), extOff));

        VerifyOrQuit(nexus.SubmitExternalInfraIfPacket(extOff, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())) ==
                     kErrorInvalidState);

        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extB, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(0);
        VerifyOrQuit(recOff.mInfraRxs.empty());

        SuccessOrQuit(nexus.SetExternalNodePowered(extOff, true));
        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extB, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(0);
        VerifyOrQuit(recOff.mInfraRxs.size() == 1);
        VerifyOrQuit(recOff.mInfraRxs[0].mPacket == rawPkt);

        recB.mInfraRxs.clear();
        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extOff, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(0);
        VerifyOrQuit(recB.mInfraRxs.size() == 1);
        VerifyOrQuit(recB.mInfraRxs[0].mPacket == rawPkt);
    }
}

static void TestExternalInfraIfBridgingAndPcap(void)
{
    Core                  nexus;
    Node                 &host  = nexus.CreateNode();
    Node                 &host2 = nexus.CreateNode();
    ExternalRecorder      recA{&nexus};
    ExternalRecorder      recB{&nexus};
    ExternalRecorder      recC{&nexus};
    ExternalNodeConfig    cfg;
    ExternalNodeCallbacks nullCb;
    uint32_t              extA      = kInvalidNodeId;
    uint32_t              extB      = kInvalidNodeId;
    uint32_t              extC      = kInvalidNodeId;
    uint32_t              extNullCb = kInvalidNodeId;
    Ip6::Address          extAddr;
    Ip6::Address          otherAddr;
    std::vector<uint8_t>  echoReq;
    std::vector<uint8_t>  mcastPkt;
    std::vector<uint8_t>  rawPkt;
#ifndef __EMSCRIPTEN__
    TempFile pcapFile;
#endif

    Log("---------------------------------------------------------------------------------------");
    Log("TestExternalInfraIfBridgingAndPcap");

#ifndef __EMSCRIPTEN__
    SuccessOrQuit(nexus.StartPcap(pcapFile.GetPath()));
#endif

    cfg.mChannel        = kTestChannel;
    cfg.mInfraIfEnabled = true;
    SuccessOrQuit(nexus.RegisterExternalNode(cfg, recA.MakeCallbacks(), extA));
    SuccessOrQuit(nexus.RegisterExternalNode(cfg, recB.MakeCallbacks(), extB));
    SuccessOrQuit(nexus.RegisterExternalNode(cfg, nullCb, extNullCb));

    cfg.mInfraIfEnabled = false;
    SuccessOrQuit(nexus.RegisterExternalNode(cfg, recC.MakeCallbacks(), extC));

    SuccessOrQuit(extAddr.FromString("fe80::200:ff:fe00:cafe"));
    echoReq = BuildIcmp6EchoRequest(extAddr, host.mInfraIf.GetLinkLocalAddress(), kEchoId, kEchoSeq);

    SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, echoReq.data(), static_cast<uint16_t>(echoReq.size())));
    nexus.AdvanceTime(0);

    VerifyOrQuit(recA.mInfraRxs.size() == 1);
    VerifyOrQuit(recB.mInfraRxs.size() == 1);
    VerifyOrQuit(recC.mInfraRxs.empty());

    {
        const std::vector<uint8_t> &reply = recA.mInfraRxs[0].mPacket;
        Ip6::Header                 replyIp6;

        VerifyOrQuit(reply.size() >= sizeof(Ip6::Header) + 8);
        memcpy(&replyIp6, reply.data(), sizeof(replyIp6));
        VerifyOrQuit(replyIp6.IsVersion6());
        VerifyOrQuit(replyIp6.GetSource() == host.mInfraIf.GetLinkLocalAddress());
        VerifyOrQuit(replyIp6.GetDestination() == extAddr);
        VerifyOrQuit(replyIp6.GetNextHeader() == Ip6::kProtoIcmp6);
        VerifyOrQuit(reply[sizeof(Ip6::Header)] == Ip6::Icmp6Header::kTypeEchoReply);
        VerifyOrQuit(BigEndian::ReadUint16(&reply[sizeof(Ip6::Header) + 4]) == kEchoId);
        VerifyOrQuit(BigEndian::ReadUint16(&reply[sizeof(Ip6::Header) + 6]) == kEchoSeq);
        VerifyOrQuit(recB.mInfraRxs[0].mPacket == reply);
    }

    recA.mInfraRxs.clear();
    recB.mInfraRxs.clear();
    recC.mInfraRxs.clear();

    host.mInfraIf.SendEchoRequest(host.mInfraIf.GetLinkLocalAddress(), host2.mInfraIf.GetLinkLocalAddress(), 0x1111, 8);
    nexus.AdvanceTime(0);
    VerifyOrQuit(recA.mInfraRxs.empty());
    VerifyOrQuit(recB.mInfraRxs.empty());
    VerifyOrQuit(recC.mInfraRxs.empty());

    {
        Ip6::Prefix pioPrefix;

        SuccessOrQuit(pioPrefix.FromString("2001:db8:cafe::/64"));
        host.mInfraIf.SendRouterAdvertisement(Ip6::Address::GetLinkLocalAllNodesMulticast(), &pioPrefix, nullptr);
        nexus.AdvanceTime(0);

        VerifyOrQuit(recA.mInfraRxs.size() == 1);
        VerifyOrQuit(recB.mInfraRxs.size() == 1);
        VerifyOrQuit(recC.mInfraRxs.empty());
    }

    SuccessOrQuit(otherAddr.FromString("fe80::200:ff:fe00:babe"));
    {
        uint8_t payload[4] = {1, 2, 3, 4};

        mcastPkt = BuildRawIp6Packet(extAddr, Ip6::Address::GetLinkLocalAllNodesMulticast(), kCustomProto, payload,
                                     sizeof(payload));
        rawPkt   = BuildRawIp6Packet(extAddr, otherAddr, kCustomProto, payload, sizeof(payload));

        recA.mInfraRxs.clear();
        recB.mInfraRxs.clear();
        recC.mInfraRxs.clear();

        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, mcastPkt.data(), static_cast<uint16_t>(mcastPkt.size())));
        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(0);

        VerifyOrQuit(recA.mInfraRxs.empty());
        VerifyOrQuit(recB.mInfraRxs.size() == 2);
        VerifyOrQuit(recB.mInfraRxs[0].mPacket == mcastPkt);
        VerifyOrQuit(recB.mInfraRxs[1].mPacket == rawPkt);
        VerifyOrQuit(recC.mInfraRxs.empty());

        SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extC, true));
        SuccessOrQuit(
            nexus.SubmitExternalInfraIfPacket(extNullCb, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(0);

        VerifyOrQuit(recA.mInfraRxs.size() == 1);
        VerifyOrQuit(recA.mInfraRxs[0].mPacket == rawPkt);
        VerifyOrQuit(recB.mInfraRxs.size() == 3);
        VerifyOrQuit(recC.mInfraRxs.size() == 1);
        VerifyOrQuit(recC.mInfraRxs[0].mPacket == rawPkt);
    }

#ifndef __EMSCRIPTEN__
    {
        static constexpr uint16_t kOversizedPayloadLen =
            Pcapng::Encoder::kSnapLength - Pcapng::Encoder::kEthernetHeaderSize - sizeof(Ip6::Header) + 8;

        uint64_t             pcapCountBefore = nexus.GetPcapFrameCount();
        std::vector<uint8_t> oversizedPayload(kOversizedPayloadLen, 0x55);
        std::vector<uint8_t> oversizedPkt =
            BuildRawIp6Packet(extAddr, otherAddr, kCustomProto, oversizedPayload.data(), kOversizedPayloadLen);
        std::vector<ParsedEthernetFrame> frames;
        InfraIf::LinkLayerAddress        extAMac;
        InfraIf::LinkLayerAddress        hostMac;
        const uint8_t                    bcastMac[6]  = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
        const uint8_t                    mcastMac[6]  = {0x33, 0x33, 0x00, 0x00, 0x00, 0x01};
        bool                             sawExtToHost = false;
        bool                             sawHostToExt = false;
        bool                             sawExtMcast  = false;
        bool                             sawExtToExt  = false;

        recB.mInfraRxs.clear();
        SuccessOrQuit(
            nexus.SubmitExternalInfraIfPacket(extA, oversizedPkt.data(), static_cast<uint16_t>(oversizedPkt.size())));
        nexus.AdvanceTime(0);
        VerifyOrQuit(nexus.GetPcapFrameCount() == pcapCountBefore);
        VerifyOrQuit(recB.mInfraRxs.size() == 1);
        VerifyOrQuit(recB.mInfraRxs[0].mPacket.size() == oversizedPkt.size());

        nexus.StopPcap();

        InfraIf::GetLinkLayerAddress(extA, extAMac);
        host.mInfraIf.GetLinkLayerAddress(hostMac);
        ReadEthernetPcapFrames(pcapFile.GetPath(), frames);
        VerifyOrQuit(frames.size() >= 6);

        for (const ParsedEthernetFrame &frame : frames)
        {
            VerifyOrQuit(frame.mEtherType == 0x86dd);

            if ((memcmp(frame.mSrcMac, extAMac.GetBytes(), 6) == 0) &&
                (memcmp(frame.mDstMac, hostMac.GetBytes(), 6) == 0) && (frame.mPayload == echoReq))
            {
                sawExtToHost = true;
            }
            else if ((memcmp(frame.mSrcMac, hostMac.GetBytes(), 6) == 0) && (memcmp(frame.mDstMac, bcastMac, 6) == 0) &&
                     (frame.mPayload.size() >= sizeof(Ip6::Header) + 8) &&
                     (frame.mPayload[sizeof(Ip6::Header)] == Ip6::Icmp6Header::kTypeEchoReply))
            {
                sawHostToExt = true;
            }
            else if ((memcmp(frame.mSrcMac, extAMac.GetBytes(), 6) == 0) && (memcmp(frame.mDstMac, mcastMac, 6) == 0) &&
                     (frame.mPayload == mcastPkt))
            {
                sawExtMcast = true;
            }
            else if ((memcmp(frame.mSrcMac, extAMac.GetBytes(), 6) == 0) && (memcmp(frame.mDstMac, bcastMac, 6) == 0) &&
                     (frame.mPayload == rawPkt))
            {
                sawExtToExt = true;
            }
        }

        VerifyOrQuit(sawExtToHost);
        VerifyOrQuit(sawHostToExt);
        VerifyOrQuit(sawExtMcast);
        VerifyOrQuit(sawExtToExt);
    }
#endif // !__EMSCRIPTEN__
}

static void TestExternalInfraIfImpairmentAndLinkModel(void)
{
    Log("---------------------------------------------------------------------------------------");
    Log("TestExternalInfraIfImpairmentAndLinkModel");

    {
        Core                 nexus;
        ExternalRecorder     recA{&nexus};
        ExternalRecorder     recB{&nexus};
        ExternalNodeConfig   cfg;
        uint32_t             extA = kInvalidNodeId;
        uint32_t             extB = kInvalidNodeId;
        Ip6::Address         addrA;
        Ip6::Address         addrB;
        uint8_t              payload[4] = {0xaa, 0xbb, 0xcc, 0xdd};
        std::vector<uint8_t> rawPkt;
        uint64_t             t0;

        cfg.mChannel        = kTestChannel;
        cfg.mInfraIfEnabled = true;
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, recA.MakeCallbacks(), extA));
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, recB.MakeCallbacks(), extB));

        SuccessOrQuit(addrA.FromString("fe80::10"));
        SuccessOrQuit(addrB.FromString("fe80::20"));
        rawPkt = BuildRawIp6Packet(addrA, addrB, kCustomProto, payload, sizeof(payload));

        nexus.SetInfraIfImpairmentHook(
            [](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);

                aAction.mDrop      = true;
                aAction.mDuplicate = true;
            });

        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(20);
        VerifyOrQuit(recB.mInfraRxs.empty());

        nexus.SetInfraIfImpairmentHook(
            [](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aContext);

                aPacket.back() ^= 0xff;
                aAction.mDelayUs = 15000;
            });

        t0 = nexus.GetNowMicro64();
        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(14);
        VerifyOrQuit(recB.mInfraRxs.empty());
        nexus.AdvanceTime(1);
        VerifyOrQuit(recB.mInfraRxs.size() == 1);
        VerifyOrQuit(recB.mInfraRxs[0].mDeliveredUs == (t0 + 15000));
        VerifyOrQuit(recB.mInfraRxs[0].mPacket.back() == static_cast<uint8_t>(rawPkt.back() ^ 0xff));

        nexus.SetInfraIfImpairmentHook(
            [](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);

                aAction.mDelayUs          = 0;
                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 0;
            });

        recB.mInfraRxs.clear();
        t0 = nexus.GetNowMicro64();
        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(0);
        VerifyOrQuit(recB.mInfraRxs.size() == 2);
        VerifyOrQuit(recB.mInfraRxs[0].mDeliveredUs == t0);
        VerifyOrQuit(recB.mInfraRxs[1].mDeliveredUs == t0);

        nexus.SetInfraIfImpairmentHook(
            [](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);

                aAction.mDelayUs          = 5000;
                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 7000;
            });

        recB.mInfraRxs.clear();
        t0 = nexus.GetNowMicro64();
        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(20);
        VerifyOrQuit(recB.mInfraRxs.size() == 2);
        VerifyOrQuit(recB.mInfraRxs[0].mDeliveredUs == (t0 + 5000));
        VerifyOrQuit(recB.mInfraRxs[1].mDeliveredUs == (t0 + 12000));

        {
            ExternalRecorder       recC{&nexus};
            uint32_t               extC = kInvalidNodeId;
            std::vector<uint8_t>   psdu = BuildDataFramePsdu(kTestPanId, kInProcShort, kExtShort, 0x61, false, 12);
            ExternalRadioTxRequest req;

            SuccessOrQuit(nexus.RegisterExternalNode(cfg, recC.MakeCallbacks(), extC));

            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    OT_UNUSED_VARIABLE(aInfo);
                    OT_UNUSED_VARIABLE(aPsdu);
                    OT_UNUSED_VARIABLE(aContext);
                    aAction.mDelayUs = 10000;
                });
            nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                              PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);
                aAction.mDelayUs = 10000;
            });

            recB.mRxFrames.clear();
            recB.mInfraRxs.clear();

            req.mPsdu         = psdu.data();
            req.mLength       = static_cast<uint16_t>(psdu.size());
            req.mChannel      = kTestChannel;
            req.mAckRequested = false;

            SuccessOrQuit(nexus.SubmitExternalRadioTx(extA, req));
            SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extA, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
            nexus.AdvanceTime(2);

            SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extB, false));
            SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extB, true));
            nexus.AdvanceTime(20);

            VerifyOrQuit(recB.mInfraRxs.empty());
            VerifyOrQuit(recB.mRxFrames.size() == 1);
            VerifyOrQuit(recC.mInfraRxs.size() == 1);
            VerifyOrQuit(recC.mInfraRxs[0].mPacket == rawPkt);

            nexus.SetRadioImpairmentHook(nullptr);
            nexus.SetInfraIfImpairmentHook(nullptr);
            SuccessOrQuit(nexus.UnregisterExternalNode(extC));
        }

        {
            struct ReplaceInProcTargetCtx
            {
                Core              *mCore   = nullptr;
                uint32_t           mNodeId = kInvalidNodeId;
                ExternalNodeConfig mConfig;
                ExternalRecorder  *mExtRec   = nullptr;
                bool               mReplaced = false;
            } replaceCtx;

            Node                &targetHost = nexus.CreateNode();
            ExternalRecorder     replacedRec{&nexus};
            std::vector<uint8_t> toHostPkt = BuildRawIp6Packet(addrA, targetHost.mInfraIf.GetLinkLocalAddress(),
                                                               kCustomProto, payload, sizeof(payload));

            replaceCtx.mCore   = &nexus;
            replaceCtx.mNodeId = targetHost.GetId();
            replaceCtx.mConfig = cfg;
            replaceCtx.mExtRec = &replacedRec;

            nexus.SetInfraIfImpairmentHook(
                [](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction,
                   void *aContext) {
                    OT_UNUSED_VARIABLE(aPacket);
                    OT_UNUSED_VARIABLE(aAction);

                    auto *c = static_cast<ReplaceInProcTargetCtx *>(aContext);

                    if (!c->mReplaced && (aInfo.mDstNodeId == c->mNodeId))
                    {
                        c->mReplaced = true;
                        SuccessOrQuit(c->mCore->RemoveNode(c->mNodeId));
                        SuccessOrQuit(
                            c->mCore->RegisterExternalNodeWithId(c->mNodeId, c->mConfig, c->mExtRec->MakeCallbacks()));
                    }
                },
                &replaceCtx);

            SuccessOrQuit(
                nexus.SubmitExternalInfraIfPacket(extA, toHostPkt.data(), static_cast<uint16_t>(toHostPkt.size())));
            nexus.AdvanceTime(5);

            VerifyOrQuit(replaceCtx.mReplaced);
            VerifyOrQuit(replacedRec.mInfraRxs.empty());

            nexus.SetInfraIfImpairmentHook(nullptr);
            SuccessOrQuit(nexus.UnregisterExternalNode(replaceCtx.mNodeId));
        }
    }

    {
        static constexpr uint64_t kLatencyUs    = 20000;
        static constexpr uint64_t kBitrateBps   = 800000;
        static constexpr uint64_t kExpectedTxUs = 1000;
        static constexpr uint16_t kPayloadLen   = 60;

        Core                 nexus;
        ExternalRecorder     recA{&nexus};
        ExternalRecorder     recB{&nexus};
        ExternalNodeConfig   cfg;
        InfraIfLinkParams    params;
        uint32_t             extA = kInvalidNodeId;
        uint32_t             extB = kInvalidNodeId;
        Ip6::Address         globalA;
        Ip6::Address         globalB;
        Ip6::Address         linkLocalA;
        Ip6::Address         linkLocalB;
        uint8_t              payload[kPayloadLen];
        std::vector<uint8_t> globalPkt;
        std::vector<uint8_t> linkLocalPkt;
        uint64_t             t0;

        memset(payload, 0x33, sizeof(payload));
        SuccessOrQuit(globalA.FromString("2001:db8:1::1"));
        SuccessOrQuit(globalB.FromString("2001:db8:1::2"));
        SuccessOrQuit(linkLocalA.FromString("fe80::1"));
        SuccessOrQuit(linkLocalB.FromString("fe80::2"));
        globalPkt    = BuildRawIp6Packet(globalA, globalB, kCustomProto, payload, sizeof(payload));
        linkLocalPkt = BuildRawIp6Packet(linkLocalA, linkLocalB, kCustomProto, payload, sizeof(payload));

        cfg.mChannel        = kTestChannel;
        cfg.mInfraIfEnabled = true;
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, recA.MakeCallbacks(), extA));
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, recB.MakeCallbacks(), extB));

        params.mEnabled         = true;
        params.mLatencyUs       = kLatencyUs;
        params.mBitrateBps      = kBitrateBps;
        params.mMaxQueuePackets = 2;
        nexus.SetInfraIfLinkParams(params);

        t0 = nexus.GetNowMicro64();
        for (uint8_t i = 0; i < 4; i++)
        {
            globalPkt.back() = i;
            SuccessOrQuit(
                nexus.SubmitExternalInfraIfPacket(extA, globalPkt.data(), static_cast<uint16_t>(globalPkt.size())));
        }

        nexus.AdvanceTime(0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 4);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedQueueFull == 2);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 2);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 200);
        VerifyOrQuit(recB.mInfraRxs.empty());

        nexus.AdvanceTime(50);
        VerifyOrQuit(recB.mInfraRxs.size() == 2);
        VerifyOrQuit(recB.mInfraRxs[0].mPacket.back() == 0);
        VerifyOrQuit(recB.mInfraRxs[0].mDeliveredUs == (t0 + kExpectedTxUs + kLatencyUs));
        VerifyOrQuit(recB.mInfraRxs[1].mPacket.back() == 1);
        VerifyOrQuit(recB.mInfraRxs[1].mDeliveredUs == (t0 + (2 * kExpectedTxUs) + kLatencyUs));
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 2);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);

        recB.mInfraRxs.clear();
        nexus.GetInfraIfLinkModel().ResetStats();
        params.mLossRate = 1.0;
        nexus.SetInfraIfLinkParams(params);

        SuccessOrQuit(
            nexus.SubmitExternalInfraIfPacket(extA, globalPkt.data(), static_cast<uint16_t>(globalPkt.size())));
        nexus.AdvanceTime(50);
        VerifyOrQuit(recB.mInfraRxs.empty());
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 1);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDroppedLoss == 1);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);

        nexus.GetInfraIfLinkModel().ResetStats();
        params.mLossRate        = 0.0;
        params.mBitrateBps      = 0;
        params.mMaxQueuePackets = 0;
        params.mBypassLinkLocal = true;
        nexus.SetInfraIfLinkParams(params);

        t0 = nexus.GetNowMicro64();
        SuccessOrQuit(
            nexus.SubmitExternalInfraIfPacket(extA, linkLocalPkt.data(), static_cast<uint16_t>(linkLocalPkt.size())));
        nexus.AdvanceTime(0);
        VerifyOrQuit(recB.mInfraRxs.size() == 1);
        VerifyOrQuit(recB.mInfraRxs[0].mDeliveredUs == t0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 0);

        recB.mInfraRxs.clear();
        nexus.SetInfraIfImpairmentHook(
            [](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);
                aAction.mDelayUs = 5000;
            });

        t0 = nexus.GetNowMicro64();
        SuccessOrQuit(
            nexus.SubmitExternalInfraIfPacket(extA, globalPkt.data(), static_cast<uint16_t>(globalPkt.size())));
        nexus.AdvanceTime(30);
        VerifyOrQuit(recB.mInfraRxs.size() == 1);
        VerifyOrQuit(recB.mInfraRxs[0].mDeliveredUs == (t0 + 5000 + kLatencyUs));
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mSubmittedPackets == 1);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 1);
        nexus.SetInfraIfImpairmentHook(nullptr);

        recB.mInfraRxs.clear();
        nexus.GetInfraIfLinkModel().ResetStats();
        params.mBitrateBps      = kBitrateBps;
        params.mMaxQueuePackets = 8;
        params.mBypassLinkLocal = false;
        nexus.SetInfraIfLinkParams(params);

        SuccessOrQuit(
            nexus.SubmitExternalInfraIfPacket(extA, globalPkt.data(), static_cast<uint16_t>(globalPkt.size())));
        SuccessOrQuit(
            nexus.SubmitExternalInfraIfPacket(extA, globalPkt.data(), static_cast<uint16_t>(globalPkt.size())));
        nexus.AdvanceTime(0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 2);
        SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extA, false));
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 0);
        SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extB, false));
        SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extB, true));
        nexus.AdvanceTime(50);
        VerifyOrQuit(recB.mInfraRxs.empty());
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);

        SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extA, true));
        SuccessOrQuit(
            nexus.SubmitExternalInfraIfPacket(extA, globalPkt.data(), static_cast<uint16_t>(globalPkt.size())));
        SuccessOrQuit(
            nexus.SubmitExternalInfraIfPacket(extA, globalPkt.data(), static_cast<uint16_t>(globalPkt.size())));
        nexus.AdvanceTime(0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 2);
        SuccessOrQuit(nexus.SetExternalNodePowered(extA, false));
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 0);
        SuccessOrQuit(nexus.SetExternalNodePowered(extB, false));
        SuccessOrQuit(nexus.SetExternalNodePowered(extB, true));
        nexus.AdvanceTime(50);
        VerifyOrQuit(recB.mInfraRxs.empty());
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);

        SuccessOrQuit(nexus.SetExternalNodePowered(extA, true));
        SuccessOrQuit(
            nexus.SubmitExternalInfraIfPacket(extA, globalPkt.data(), static_cast<uint16_t>(globalPkt.size())));
        SuccessOrQuit(
            nexus.SubmitExternalInfraIfPacket(extA, globalPkt.data(), static_cast<uint16_t>(globalPkt.size())));
        nexus.AdvanceTime(0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 2);
        SuccessOrQuit(nexus.UnregisterExternalNode(extA));
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueueBytes == 0);

        SuccessOrQuit(nexus.UnregisterExternalNode(extB));
        SuccessOrQuit(nexus.RegisterExternalNodeWithId(extB, cfg, recB.MakeCallbacks()));
        nexus.AdvanceTime(50);
        VerifyOrQuit(recB.mInfraRxs.empty());
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);
    }
}

static void TestExternalInfraIfReentrancy(void)
{
    enum Action : uint8_t
    {
        kActionNone,
        kActionUnregisterSelf,
        kActionReplaceSelf,
        kActionPowerOffSelf,
        kActionPowerCycleSelf,
        kActionDisableSelf,
        kActionDisableCycleSelf,
        kActionUnregisterOther,
        kActionPowerCycleOther,
        kActionDisableCycleOther,
        kActionDisableSender,
        kActionChainReply,
        kActionResetCore,
    };

    struct ReentrantInfraCtx
    {
        Core                *mCore     = nullptr;
        Action               mAction   = kActionNone;
        uint32_t             mTargetId = kInvalidNodeId;
        uint32_t             mRxCount  = 0;
        ExternalNodeConfig   mReplaceConfig;
        ExternalRecorder    *mReplacementRec = nullptr;
        std::vector<uint8_t> mReplyPacket;
    };

    auto makeCallbacks = [](ReentrantInfraCtx &aCtx) {
        ExternalNodeCallbacks cb;

        cb.mContext     = &aCtx;
        cb.mOnInfraIfRx = [](uint32_t aNodeId, const uint8_t *aBytes, uint16_t aLength, void *aContext) {
            OT_UNUSED_VARIABLE(aBytes);
            OT_UNUSED_VARIABLE(aLength);

            auto  *ctx    = static_cast<ReentrantInfraCtx *>(aContext);
            Action action = ctx->mAction;

            ctx->mRxCount++;
            ctx->mAction = kActionNone;

            switch (action)
            {
            case kActionNone:
                break;

            case kActionUnregisterSelf:
                SuccessOrQuit(ctx->mCore->UnregisterExternalNode(aNodeId));
                break;

            case kActionReplaceSelf:
                SuccessOrQuit(ctx->mCore->UnregisterExternalNode(aNodeId));
                SuccessOrQuit(ctx->mCore->RegisterExternalNodeWithId(aNodeId, ctx->mReplaceConfig,
                                                                     ctx->mReplacementRec->MakeCallbacks()));
                break;

            case kActionPowerOffSelf:
                SuccessOrQuit(ctx->mCore->SetExternalNodePowered(aNodeId, false));
                break;

            case kActionPowerCycleSelf:
                SuccessOrQuit(ctx->mCore->SetExternalNodePowered(aNodeId, false));
                SuccessOrQuit(ctx->mCore->SetExternalNodePowered(aNodeId, true));
                break;

            case kActionDisableSelf:
                SuccessOrQuit(ctx->mCore->SetExternalNodeInfraIfEnabled(aNodeId, false));
                break;

            case kActionDisableCycleSelf:
                SuccessOrQuit(ctx->mCore->SetExternalNodeInfraIfEnabled(aNodeId, false));
                SuccessOrQuit(ctx->mCore->SetExternalNodeInfraIfEnabled(aNodeId, true));
                break;

            case kActionUnregisterOther:
                SuccessOrQuit(ctx->mCore->UnregisterExternalNode(ctx->mTargetId));
                break;

            case kActionPowerCycleOther:
                SuccessOrQuit(ctx->mCore->SetExternalNodePowered(ctx->mTargetId, false));
                SuccessOrQuit(ctx->mCore->SetExternalNodePowered(ctx->mTargetId, true));
                break;

            case kActionDisableCycleOther:
                SuccessOrQuit(ctx->mCore->SetExternalNodeInfraIfEnabled(ctx->mTargetId, false));
                SuccessOrQuit(ctx->mCore->SetExternalNodeInfraIfEnabled(ctx->mTargetId, true));
                break;

            case kActionDisableSender:
                SuccessOrQuit(ctx->mCore->SetExternalNodeInfraIfEnabled(ctx->mTargetId, false));
                break;

            case kActionChainReply:
                SuccessOrQuit(ctx->mCore->SubmitExternalInfraIfPacket(aNodeId, ctx->mReplyPacket.data(),
                                                                      static_cast<uint16_t>(ctx->mReplyPacket.size())));
                break;

            case kActionResetCore:
                ctx->mCore->Reset();
                break;
            }
        };

        return cb;
    };

    Ip6::Address         addrA;
    Ip6::Address         addrB;
    uint8_t              payload[4] = {0xde, 0xad, 0xbe, 0xef};
    std::vector<uint8_t> rawPkt;
    ExternalNodeConfig   cfg;

    Log("---------------------------------------------------------------------------------------");
    Log("TestExternalInfraIfReentrancy");

    SuccessOrQuit(addrA.FromString("fe80::100"));
    SuccessOrQuit(addrB.FromString("fe80::200"));
    rawPkt = BuildRawIp6Packet(addrA, addrB, kCustomProto, payload, sizeof(payload));

    cfg.mChannel        = kTestChannel;
    cfg.mInfraIfEnabled = true;

    {
        const Action kSelfActions[] = {
            kActionUnregisterSelf, kActionReplaceSelf, kActionPowerOffSelf,
            kActionPowerCycleSelf, kActionDisableSelf, kActionDisableCycleSelf,
        };

        for (Action action : kSelfActions)
        {
            Core              nexus;
            ExternalRecorder  txRec{&nexus};
            ExternalRecorder  replacementRec{&nexus};
            ReentrantInfraCtx rxCtx;
            uint32_t          extTx = kInvalidNodeId;
            uint32_t          extRx = kInvalidNodeId;

            rxCtx.mCore           = &nexus;
            rxCtx.mAction         = action;
            rxCtx.mReplaceConfig  = cfg;
            rxCtx.mReplacementRec = &replacementRec;

            nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                              PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);

                aAction.mDelayUs          = 0;
                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 0;
            });

            SuccessOrQuit(nexus.RegisterExternalNode(cfg, txRec.MakeCallbacks(), extTx));
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(rxCtx), extRx));

            SuccessOrQuit(
                nexus.SubmitExternalInfraIfPacket(extTx, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
            nexus.AdvanceTime(5);

            VerifyOrQuit(rxCtx.mRxCount == 1);
            VerifyOrQuit(replacementRec.mInfraRxs.empty());

            if (action == kActionUnregisterSelf)
            {
                VerifyOrQuit(!nexus.HasExternalNode(extRx));
            }
            else
            {
                VerifyOrQuit(nexus.HasExternalNode(extRx));
            }
        }
    }

    {
        const Action kSiblingActions[] = {
            kActionUnregisterOther,
            kActionPowerCycleOther,
            kActionDisableCycleOther,
        };

        for (Action action : kSiblingActions)
        {
            Core              nexus;
            ExternalRecorder  txRec{&nexus};
            ExternalRecorder  siblingRec{&nexus};
            ReentrantInfraCtx firstRxCtx;
            uint32_t          extTx      = kInvalidNodeId;
            uint32_t          extFirst   = kInvalidNodeId;
            uint32_t          extSibling = kInvalidNodeId;

            SuccessOrQuit(nexus.RegisterExternalNode(cfg, txRec.MakeCallbacks(), extTx));
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(firstRxCtx), extFirst));
            SuccessOrQuit(nexus.RegisterExternalNode(cfg, siblingRec.MakeCallbacks(), extSibling));

            firstRxCtx.mCore     = &nexus;
            firstRxCtx.mAction   = action;
            firstRxCtx.mTargetId = extSibling;

            SuccessOrQuit(
                nexus.SubmitExternalInfraIfPacket(extTx, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
            nexus.AdvanceTime(1);

            VerifyOrQuit(firstRxCtx.mRxCount == 1);
            VerifyOrQuit(siblingRec.mInfraRxs.empty());
        }
    }

    {
        Core              nexus;
        ExternalRecorder  txRec{&nexus};
        ReentrantInfraCtx rxCtx;
        uint32_t          extTx = kInvalidNodeId;
        uint32_t          extRx = kInvalidNodeId;

        SuccessOrQuit(nexus.RegisterExternalNode(cfg, txRec.MakeCallbacks(), extTx));
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(rxCtx), extRx));

        rxCtx.mCore     = &nexus;
        rxCtx.mAction   = kActionDisableSender;
        rxCtx.mTargetId = extTx;

        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extTx, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extTx, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(1);

        VerifyOrQuit(rxCtx.mRxCount == 1);
    }

    {
        Core                 nexus;
        ExternalRecorder     txRec{&nexus};
        ReentrantInfraCtx    rxCtx;
        uint32_t             extTx           = kInvalidNodeId;
        uint32_t             extRx           = kInvalidNodeId;
        uint8_t              replyPayload[2] = {0x42, 0x99};
        std::vector<uint8_t> replyPkt =
            BuildRawIp6Packet(addrB, addrA, kCustomProto, replyPayload, sizeof(replyPayload));

        rxCtx.mCore        = &nexus;
        rxCtx.mAction      = kActionChainReply;
        rxCtx.mReplyPacket = replyPkt;

        SuccessOrQuit(nexus.RegisterExternalNode(cfg, txRec.MakeCallbacks(), extTx));
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(rxCtx), extRx));

        SuccessOrQuit(nexus.SubmitExternalInfraIfPacket(extTx, rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(0);

        VerifyOrQuit(rxCtx.mRxCount == 1);
        VerifyOrQuit(txRec.mInfraRxs.size() == 1);
        VerifyOrQuit(txRec.mInfraRxs[0].mPacket == replyPkt);
    }

    for (uint8_t mode = 0; mode < 3; mode++)
    {
        Core              nexus;
        Node             &inProc = nexus.CreateNode();
        ExternalRecorder  siblingRec{&nexus};
        ReentrantInfraCtx resetCtx;
        uint32_t          extReset   = kInvalidNodeId;
        uint32_t          extSibling = kInvalidNodeId;
        uint32_t          postReset  = kInvalidNodeId;

        nexus.AdvanceTime(50);

        resetCtx.mCore   = &nexus;
        resetCtx.mAction = kActionResetCore;

        SuccessOrQuit(nexus.RegisterExternalNode(cfg, makeCallbacks(resetCtx), extReset));
        SuccessOrQuit(nexus.RegisterExternalNode(cfg, siblingRec.MakeCallbacks(), extSibling));

        if (mode == 0)
        {
            nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                              PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);
                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 0;
            });
        }
        else if (mode == 1)
        {
            InfraIfLinkParams params;

            params.mEnabled   = true;
            params.mLatencyUs = 10000;
            nexus.SetInfraIfLinkParams(params);
        }
        else
        {
            nexus.SetInfraIfImpairmentHook([](const InfraIfPacketInfo &aInfo, std::vector<uint8_t> &aPacket,
                                              PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPacket);
                OT_UNUSED_VARIABLE(aContext);
                aAction.mDelayUs = 10000;
            });
        }

        SuccessOrQuit(inProc.mInfraIf.SendRawIp6(rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        SuccessOrQuit(inProc.mInfraIf.SendRawIp6(rawPkt.data(), static_cast<uint16_t>(rawPkt.size())));
        nexus.AdvanceTime(25);

        VerifyOrQuit(resetCtx.mRxCount == 1);
        VerifyOrQuit(siblingRec.mInfraRxs.empty());
        VerifyOrQuit(!nexus.HasExternalNode(extReset));
        VerifyOrQuit(!nexus.HasExternalNode(extSibling));
        VerifyOrQuit(nexus.GetNowMicro64() == 0);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mDeliveredPackets == 0);

        SuccessOrQuit(nexus.RegisterExternalNode(cfg, siblingRec.MakeCallbacks(), postReset));
        VerifyOrQuit(postReset == 0);
    }
}

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
static void TestTimedExternalRxAndAckTurnaround(void)
{
    Log("---------------------------------------------------------------------------------------");
    Log("TestTimedExternalRxAndAckTurnaround");

    {
        Core               nexus;
        TestObserver       observer;
        ExternalRecorder   extRec{&nexus};
        ExternalRecorder   probeRec{&nexus};
        ExternalNodeConfig extCfg;
        ExternalNodeConfig probeCfg;
        Node              &txNode    = nexus.CreateNode();
        Node              &ccaNode   = nexus.CreateNode();
        Node              &rssiNode  = nexus.CreateNode();
        uint32_t           extId     = kInvalidNodeId;
        uint32_t           probeId   = kInvalidNodeId;
        int8_t             idleRssi  = static_cast<int8_t>(RadioModel::kDefaultNoiseFloorDbm);
        uint64_t           immAckDur = Radio::CalcFrameDurationUs(kImmAckLen);
#ifndef __EMSCRIPTEN__
        TempFile pcapFile;
#endif

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());
        nexus.AddObserver(observer);
#ifndef __EMSCRIPTEN__
        SuccessOrQuit(nexus.StartPcap(pcapFile.GetPath()));
#endif

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        ccaNode.SetPosition(8.0f, 0.0f, 0.0f);
        rssiNode.SetPosition(12.0f, 0.0f, 0.0f);

        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);
        SetupRawRadioNode(ccaNode, kTestPanId, 0x3003, kTestChannel);
        SetupRawRadioNode(rssiNode, kTestPanId, 0x4004, kTestChannel);
        SuccessOrQuit(otPlatRadioSetTransmitPower(&txNode.GetInstance(), 0));

        extCfg.mX       = 10.0f;
        extCfg.mChannel = kTestChannel;
        extCfg.mTxPower = -2;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        probeCfg.mX       = 11.0f;
        probeCfg.mChannel = kTestChannel;
        probeCfg.mRxOn    = false;
        SuccessOrQuit(nexus.RegisterExternalNode(probeCfg, probeRec.MakeCallbacks(), probeId));

        {
            uint64_t        startUs;
            uint64_t        txDurUs;
            RadioEndpoint   extEndpoint;
            int16_t         expectedRssi;
            TimedPhaseProbe probeCca;
            TimedPhaseProbe probeAir;
            TimedPhaseProbe probeDone;

            PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x10, false, true, 24);
            txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
            startUs = nexus.GetNowMicro64() + 500;
            SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));

            probeCca.mNode  = &txNode;
            probeAir.mNode  = &txNode;
            probeDone.mNode = &txNode;
            nexus.GetScheduler().ScheduleAt(startUs - 64, HandleTimedPhaseProbe, &probeCca);
            nexus.GetScheduler().ScheduleAt(startUs + 50, HandleTimedPhaseProbe, &probeAir);
            nexus.GetScheduler().ScheduleAt(startUs + txDurUs + 1, HandleTimedPhaseProbe, &probeDone);

            nexus.AdvanceTime(5);

            VerifyOrQuit(probeCca.mFired && (probeCca.mObservedPhase == Radio::kTimedTxCca));
            VerifyOrQuit(probeAir.mFired && (probeAir.mObservedPhase == Radio::kTimedTxAir));
            VerifyOrQuit(probeDone.mFired && (probeDone.mObservedPhase == Radio::kTimedTxIdle));
            VerifyOrQuit(extRec.mRxFrames.size() == 1);
            VerifyOrQuit(extRec.mRxFrames[0].mNodeId == extId);
            VerifyOrQuit(extRec.mRxFrames[0].mChannel == kTestChannel);
            VerifyOrQuit(extRec.mRxFrames[0].mLqi == 255);
            VerifyOrQuit(extRec.mRxFrames[0].mTimestampUs == startUs);
            VerifyOrQuit(extRec.mRxFrames[0].mDeliveredUs == startUs + txDurUs);
            VerifyOrQuit(extRec.mRxFrames[0].mPsdu[2] == 0x10);
            VerifyOrQuit(nexus.FindRadioEndpoint(extId, extEndpoint));
            expectedRssi = nexus.GetRadioModel().ComputeRssi(RadioEndpoint::FromNode(txNode), extEndpoint);
            VerifyOrQuit(extRec.mRxFrames[0].mRssi == ClampToInt8(expectedRssi));
            VerifyOrQuit(probeRec.mRxFrames.empty());
        }

        {
            struct AckHookCapture
            {
                Core                *mCore = nullptr;
                uint32_t             mCount;
                RadioPacketInfo      mInfo;
                uint64_t             mSeenUs;
                std::vector<uint8_t> mPsdu;
            } ackCap = {&nexus, 0, {}, 0, {}};

            struct NodeRssiSampleCtx
            {
                Node   *mNode;
                int8_t *mOutRssi;
            };

            struct StartScanCtx
            {
                Core    *mCore;
                uint32_t mProbeId;
            };

            uint64_t          startUs;
            uint64_t          txDurUs;
            RadioEndpoint     extEndpoint;
            int16_t           expectedAckRssi;
            TimedPhaseProbe   probeBeforeEnd;
            TimedPhaseProbe   probeTurnaround;
            TimedPhaseProbe   probeAckAir;
            TimedPhaseProbe   probeAfterAck;
            int8_t            rssiNodeDuringAck = OT_RADIO_RSSI_INVALID;
            NodeRssiSampleCtx rssiCtx           = {&rssiNode, &rssiNodeDuringAck};
            StartScanCtx      scanStartCtx      = {&nexus, probeId};
#ifndef __EMSCRIPTEN__
            uint64_t pcapBefore = nexus.GetPcapFrameCount();
#endif
            size_t obsBefore = observer.mPacketEvents.size();

            extRec.mAutoAck = true;
            extRec.mRxFrames.clear();
            probeRec.mScanDones.clear();

            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    OT_UNUSED_VARIABLE(aAction);

                    auto *cap = static_cast<AckHookCapture *>(aContext);

                    if (aInfo.mIsAck)
                    {
                        cap->mCount++;
                        cap->mInfo   = aInfo;
                        cap->mSeenUs = cap->mCore->GetNowMicro64();
                        cap->mPsdu   = aPsdu;
                    }
                },
                &ackCap);

            PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x11, true, false, 20);
            txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
            startUs = nexus.GetNowMicro64() + 200;
            SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));

            PrepareScheduledDataFrame(ccaNode, kTestChannel, kTestPanId, 0x3003, 0xffff, 0x70, false, true, 12);
            SuccessOrQuit(
                otPlatRadioScheduleTx(&ccaNode.GetInstance(), startUs + txDurUs + Radio::kAckTurnaroundUs + 150));

            probeBeforeEnd.mNode        = &txNode;
            probeTurnaround.mNode       = &txNode;
            probeTurnaround.mCore       = &nexus;
            probeTurnaround.mProbeExtId = probeId;
            probeTurnaround.mAckExtId   = extId;
            probeAckAir.mNode           = &txNode;
            probeAckAir.mCore           = &nexus;
            probeAckAir.mProbeExtId     = probeId;
            probeAckAir.mAckExtId       = extId;
            probeAfterAck.mNode         = &txNode;
            probeAfterAck.mCore         = &nexus;
            probeAfterAck.mProbeExtId   = probeId;

            nexus.GetScheduler().ScheduleAt(startUs + txDurUs - 1, HandleTimedPhaseProbe, &probeBeforeEnd);
            nexus.GetScheduler().ScheduleAt(startUs + txDurUs + 50, HandleTimedPhaseProbe, &probeTurnaround);
            nexus.GetScheduler().ScheduleAt(startUs + txDurUs + Radio::kAckTurnaroundUs + 50, HandleTimedPhaseProbe,
                                            &probeAckAir);
            nexus.GetScheduler().ScheduleAt(startUs + txDurUs + Radio::kAckTurnaroundUs + immAckDur + 1,
                                            HandleTimedPhaseProbe, &probeAfterAck);

            nexus.GetScheduler().ScheduleAt(
                startUs + txDurUs + Radio::kAckTurnaroundUs + 60,
                [](void *aContext) {
                    auto *c      = static_cast<NodeRssiSampleCtx *>(aContext);
                    *c->mOutRssi = otPlatRadioGetRssi(&c->mNode->GetInstance());
                },
                &rssiCtx);

            nexus.GetScheduler().ScheduleAt(
                startUs + txDurUs + 10,
                [](void *aContext) {
                    auto *c = static_cast<StartScanCtx *>(aContext);
                    SuccessOrQuit(c->mCore->StartExternalNodeEnergyScan(c->mProbeId, kTestChannel, 2));
                },
                &scanStartCtx);

            nexus.AdvanceTime(5);
            nexus.SetRadioImpairmentHook(nullptr);

            VerifyOrQuit(probeBeforeEnd.mFired && (probeBeforeEnd.mObservedPhase == Radio::kTimedTxAir));
            VerifyOrQuit(probeTurnaround.mFired && (probeTurnaround.mObservedPhase == Radio::kTimedTxAckTurnaround));
            VerifyOrQuit(probeTurnaround.mAckIsExternal);
            VerifyOrQuit(probeTurnaround.mSampledRssi == idleRssi);
            VerifyOrQuit(probeTurnaround.mAckScanError == kErrorBusy);

            VerifyOrQuit(probeAckAir.mFired && (probeAckAir.mObservedPhase == Radio::kTimedTxAckAir));
            VerifyOrQuit(probeAckAir.mAckIsExternal);
            VerifyOrQuit(probeAckAir.mSampledRssi > idleRssi);
            VerifyOrQuit(rssiNodeDuringAck > idleRssi);
            VerifyOrQuit(probeAckAir.mAckScanError == kErrorBusy);

            VerifyOrQuit(probeAfterAck.mFired && (probeAfterAck.mObservedPhase == Radio::kTimedTxIdle));
            VerifyOrQuit(probeAfterAck.mSampledRssi == idleRssi);
            VerifyOrQuit(probeRec.mScanDones.size() == 1);
            VerifyOrQuit(probeRec.mScanDones[0].mMaxRssi > idleRssi);

            VerifyOrQuit(extRec.mRxFrames.size() == 1);
            VerifyOrQuit(extRec.mRxFrames[0].mTimestampUs == startUs);
            VerifyOrQuit(extRec.mRxFrames[0].mDeliveredUs == startUs + txDurUs);

            VerifyOrQuit(ackCap.mCount == 1);
            VerifyOrQuit(ackCap.mInfo.mTxNodeId == extId);
            VerifyOrQuit(ackCap.mInfo.mRxNodeId == txNode.GetId());
            VerifyOrQuit(ackCap.mInfo.mChannel == kTestChannel);
            VerifyOrQuit(ackCap.mSeenUs == startUs + txDurUs + Radio::kAckTurnaroundUs + immAckDur);
            VerifyOrQuit(ackCap.mPsdu.size() == kImmAckLen);
            VerifyOrQuit(ackCap.mPsdu[2] == 0x11);
            VerifyOrQuit(nexus.FindRadioEndpoint(extId, extEndpoint));
            expectedAckRssi = nexus.GetRadioModel().ComputeRssi(extEndpoint, RadioEndpoint::FromNode(txNode));
            VerifyOrQuit(ackCap.mInfo.mRssi == ClampToInt8(expectedAckRssi));

            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 1);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mRxOk == 1);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(extId)->mMacAckFrames == 1);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(ccaNode.GetId())->mTxCcaFail == 1);

#ifndef __EMSCRIPTEN__
            VerifyOrQuit(nexus.GetPcapFrameCount() == pcapBefore + 2);
#endif
            VerifyOrQuit(observer.mPacketEvents.size() == obsBefore + 2);
            VerifyOrQuit(observer.mPacketEvents[obsBefore + 1].mIsAck);
            VerifyOrQuit(observer.mPacketEvents[obsBefore + 1].mSenderId == extId);
            VerifyOrQuit(observer.mPacketEvents[obsBefore + 1].mDestinationId == txNode.GetId());
            VerifyOrQuit(observer.mPacketEvents[obsBefore + 1].mTimestampUs ==
                         startUs + txDurUs + Radio::kAckTurnaroundUs);
            VerifyOrQuit(observer.mPacketEvents[obsBefore + 1].mDurationUs == immAckDur);
            VerifyOrQuit(observer.mPacketEvents[obsBefore + 1].mTxPowerDbm == -2);

            SuccessOrQuit(nexus.StartExternalNodeEnergyScan(extId, kTestChannel, 1));
            nexus.AdvanceTime(2);
            VerifyOrQuit(extRec.mScanDones.size() == 1);
        }

        {
            uint64_t        txDurUs;
            uint64_t        enhAckLen;
            uint64_t        enhAckDur;
            uint64_t        startUs;
            uint64_t        enhAckDoneUs = 0;
            TimedPhaseProbe probeAfterImm;
            uint64_t        txAckedBefore = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked;
            size_t          obsBefore     = observer.mPacketEvents.size();

            struct EnhAckDoneCtx
            {
                Core     *mCore;
                uint64_t *mDoneUs;
            } enhAckCtx = {&nexus, &enhAckDoneUs};

            extRec.mAutoAck    = false;
            extRec.mAutoEnhAck = true;
            extRec.mRxFrames.clear();

            nexus.SetRadioImpairmentHook(
                [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                    OT_UNUSED_VARIABLE(aPsdu);
                    OT_UNUSED_VARIABLE(aAction);

                    auto *c = static_cast<EnhAckDoneCtx *>(aContext);

                    if (aInfo.mIsAck)
                    {
                        *c->mDoneUs = c->mCore->GetNowMicro64();
                    }
                },
                &enhAckCtx);

            PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x12, true, false, 18,
                                      Mac::Frame::kVersion2015);
            txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
            startUs = nexus.GetNowMicro64() + 200;
            SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));

            probeAfterImm.mNode = &txNode;
            nexus.GetScheduler().ScheduleAt(startUs + txDurUs + Radio::kAckTurnaroundUs + immAckDur + 50,
                                            HandleTimedPhaseProbe, &probeAfterImm);

            nexus.AdvanceTime(5);
            nexus.SetRadioImpairmentHook(nullptr);

            VerifyOrQuit(extRec.mRxFrames.size() == 1);
            VerifyOrQuit(observer.mPacketEvents.size() == obsBefore + 2);
            VerifyOrQuit(observer.mPacketEvents[obsBefore + 1].mIsAck);
            enhAckLen = observer.mPacketEvents[obsBefore + 1].mData.size();
            VerifyOrQuit(enhAckLen > kImmAckLen);
            enhAckDur = Radio::CalcFrameDurationUs(static_cast<uint16_t>(enhAckLen));
            VerifyOrQuit(observer.mPacketEvents[obsBefore + 1].mDurationUs == enhAckDur);
            VerifyOrQuit(observer.mPacketEvents[obsBefore + 1].mData[2] == 0x12);
            VerifyOrQuit(enhAckDoneUs == startUs + txDurUs + Radio::kAckTurnaroundUs + enhAckDur);
            VerifyOrQuit(probeAfterImm.mFired && (probeAfterImm.mObservedPhase == Radio::kTimedTxAckAir));
            VerifyOrQuit(probeAfterImm.mAckIsExternal);
            VerifyOrQuit(!txNode.mRadio.IsTimedTxActive());
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == txAckedBefore + 1);

            {
                Node &scanNode = nexus.CreateNode();

                scanNode.SetPosition(5.0f, 0.0f, 0.0f);
                extRec.mRxFrames.clear();
                SuccessOrQuit(scanNode.Get<Mac::Mac>().ActiveScan(
                    1u << kTestChannel, 5,
                    [](otActiveScanResult *aResult, void *aContext) {
                        OT_UNUSED_VARIABLE(aResult);
                        OT_UNUSED_VARIABLE(aContext);
                    },
                    nullptr));
                nexus.AdvanceTime(15);

                VerifyOrQuit(!extRec.mRxFrames.empty());
                VerifyOrQuit(extRec.mRxFrames[0].mChannel == kTestChannel);
                VerifyOrQuit(extRec.mRxFrames[0].mDeliveredUs ==
                             extRec.mRxFrames[0].mTimestampUs +
                                 Radio::CalcFrameDurationUs(static_cast<uint16_t>(extRec.mRxFrames[0].mPsdu.size())));
                VerifyOrQuit(!scanNode.mRadio.IsTimedTxActive());
            }
        }

        {
            uint64_t        txDurUs;
            uint64_t        startUs;
            TimedPhaseProbe probeTimeout;
            TimedPhaseProbe probeDone;
            uint64_t        noAckBefore = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck;

            extRec.mAutoAck    = false;
            extRec.mAutoEnhAck = false;
            extRec.mRxFrames.clear();

            PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x14, true, false, 16);
            txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
            startUs = nexus.GetNowMicro64() + 200;
            SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));

            probeTimeout.mNode = &txNode;
            probeDone.mNode    = &txNode;
            nexus.GetScheduler().ScheduleAt(startUs + txDurUs + Radio::kAckWaitTimeoutUs - 10, HandleTimedPhaseProbe,
                                            &probeTimeout);
            nexus.GetScheduler().ScheduleAt(startUs + txDurUs + Radio::kAckWaitTimeoutUs + 1, HandleTimedPhaseProbe,
                                            &probeDone);

            nexus.AdvanceTime(5);

            VerifyOrQuit(extRec.mRxFrames.size() == 1);
            VerifyOrQuit(probeTimeout.mFired && (probeTimeout.mObservedPhase == Radio::kTimedTxAckWaitTimeout));
            VerifyOrQuit(probeDone.mFired && (probeDone.mObservedPhase == Radio::kTimedTxIdle));
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == noAckBefore + 1);
        }

#ifndef __EMSCRIPTEN__
        nexus.StopPcap();
#endif
        nexus.RemoveObserver(observer);
    }

    {
        Core               nexus;
        ExternalRecorder   extRec{&nexus};
        ExternalNodeConfig extCfg;
        Node              &txNode = nexus.CreateNode();
        uint32_t           extId  = kInvalidNodeId;
        RadioModel::Params params = RadioModel::Params::FromPreset(RadioModel::kMidisc);

        params.mShadowFadingSigmaDb  = 0.0;
        params.mTimeFadingSigmaMaxDb = 0.0;
        nexus.GetRadioModel().SetParams(params);

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        txNode.SetRadioRange(50.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);

        extCfg.mX          = 20.0f;
        extCfg.mRadioRange = 5.0f;
        extCfg.mChannel    = kTestChannel;
        extRec.mAutoAck    = true;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x15, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(extRec.mRxFrames.size() == 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(extId)->mMacAckFrames == 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 0);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 1);
    }

    {
        Core               nexus;
        TestObserver       observer;
        ExternalRecorder   extRec{&nexus};
        ExternalNodeConfig extCfg;
        Node              &txNode     = nexus.CreateNode();
        Node              &inProcPeer = nexus.CreateNode();
        SubMacRxCapture    peerCap;
        uint32_t           extId = kInvalidNodeId;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());
        nexus.AddObserver(observer);

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        inProcPeer.SetPosition(5.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);
        SetupRawRadioNode(inProcPeer, kTestPanId, 0x5005, kTestChannel);
        otPlatRadioSetPromiscuous(&inProcPeer.GetInstance(), true);
        inProcPeer.Get<Mac::SubMac>().SetPcapCallback(HandleSubMacPcap, &peerCap);

        extCfg.mX       = 6.0f;
        extCfg.mChannel = kTestChannel;
        extRec.mAutoAck = true;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x16, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(peerCap.mRxCount == 1);
        VerifyOrQuit(extRec.mRxFrames.size() == 1);
        VerifyOrQuit(observer.mPacketEvents.size() == 2);
        VerifyOrQuit(observer.mPacketEvents[1].mIsAck);
        VerifyOrQuit(observer.mPacketEvents[1].mSenderId == extId);

        observer.mPacketEvents.clear();
        extRec.mRxFrames.clear();
        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, 0x5005, 0x17, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(peerCap.mRxCount == 2);
        VerifyOrQuit(extRec.mRxFrames.size() == 1);
        VerifyOrQuit(observer.mPacketEvents.size() == 2);
        VerifyOrQuit(observer.mPacketEvents[1].mIsAck);
        VerifyOrQuit(observer.mPacketEvents[1].mSenderId == inProcPeer.GetId());

        inProcPeer.Get<Mac::SubMac>().SetPcapCallback(nullptr, nullptr);
        nexus.RemoveObserver(observer);
    }
}

static void TestTimedExternalInterferenceAndHalfDuplex(void)
{
    Log("---------------------------------------------------------------------------------------");
    Log("TestTimedExternalInterferenceAndHalfDuplex");

    {
        Core               nexus;
        ExternalRecorder   extRec{&nexus};
        ExternalNodeConfig extCfg;
        Node              &txNode = nexus.CreateNode();
        Node              &jammer = nexus.CreateNode();
        uint32_t           extId  = kInvalidNodeId;
        uint64_t           startUs;
        uint64_t           fcsErrBefore;

        nexus.SetRandomSeed(42);
        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        jammer.SetPosition(179.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);
        SetupRawRadioNode(jammer, kTestPanId, 0x3003, kTestChannel);

        extCfg.mX       = 180.0f;
        extCfg.mChannel = kTestChannel;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x20, false, false, 80);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(10);
        VerifyOrQuit(extRec.mRxFrames.size() == 1);

        extRec.mRxFrames.clear();
        fcsErrBefore = (nexus.GetKpiTracker().GetNodeKpi(extId) != nullptr)
                           ? nexus.GetKpiTracker().GetNodeKpi(extId)->mRxFcsErr
                           : 0;

        startUs = nexus.GetNowMicro64() + 100;
        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x21, false, false, 80);
        PrepareScheduledDataFrame(jammer, kTestChannel, kTestPanId, 0x3003, 0xffff, 0x22, false, false, 80);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
        SuccessOrQuit(otPlatRadioScheduleTx(&jammer.GetInstance(), startUs + 100));
        nexus.AdvanceTime(10);

        VerifyOrQuit(extRec.mRxFrames.size() == 1);
        VerifyOrQuit(extRec.mRxFrames[0].mPsdu[2] == 0x22);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(extId)->mRxFcsErr == fcsErrBefore + 1);
    }

    {
        Core               nexus;
        ExternalRecorder   extRec{&nexus};
        ExternalNodeConfig extCfg;
        Node              &txNode = nexus.CreateNode();
        Node              &jammer = nexus.CreateNode();
        uint32_t           extId  = kInvalidNodeId;
        uint64_t           startUs;
        uint64_t           txDurUs;

        nexus.SetRandomSeed(42);
        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        jammer.SetPosition(1.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);
        SetupRawRadioNode(jammer, kTestPanId, 0x3003, kTestChannel);

        extCfg.mX          = 180.0f;
        extCfg.mChannel    = kTestChannel;
        extRec.mAutoEnhAck = true;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x23, true, false, 20,
                                  Mac::Frame::kVersion2015);
        txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        startUs = nexus.GetNowMicro64() + 100;
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));

        PrepareScheduledDataFrame(jammer, kTestChannel, kTestPanId, 0x3003, 0xffff, 0x24, false, false, 60);
        SuccessOrQuit(otPlatRadioScheduleTx(&jammer.GetInstance(), startUs + txDurUs + Radio::kAckTurnaroundUs + 50));

        nexus.AdvanceTime(10);

        VerifyOrQuit(extRec.mRxFrames.size() >= 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(extId)->mMacAckFrames == 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 0);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mRxFcsErr == 1);
    }

    {
        Core               nexus;
        ExternalRecorder   extRec{&nexus};
        ExternalNodeConfig extCfg;
        Node              &txNode   = nexus.CreateNode();
        Node              &victimTx = nexus.CreateNode();
        Node              &victimRx = nexus.CreateNode();
        SubMacRxCapture    victimCap;
        uint32_t           extId = kInvalidNodeId;
        uint64_t           startUs;
        uint64_t           txDurUs;

        nexus.SetRandomSeed(42);
        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        victimTx.SetPosition(186.0f, 0.0f, 0.0f);
        victimRx.SetPosition(6.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);
        SetupRawRadioNode(victimTx, kTestPanId, 0x3003, kTestChannel);
        SetupRawRadioNode(victimRx, kTestPanId, 0x4004, kTestChannel);
        victimRx.Get<Mac::SubMac>().SetPcapCallback(HandleSubMacPcap, &victimCap);

        extCfg.mX          = 5.0f;
        extCfg.mChannel    = kTestChannel;
        extRec.mAutoEnhAck = true;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x25, true, false, 16,
                                  Mac::Frame::kVersion2015);
        txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        startUs = nexus.GetNowMicro64() + 100;
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));

        PrepareScheduledDataFrame(victimTx, kTestChannel, kTestPanId, 0x3003, 0x4004, 0x26, false, false, 60);
        SuccessOrQuit(otPlatRadioScheduleTx(&victimTx.GetInstance(), startUs + txDurUs + Radio::kAckTurnaroundUs + 50));

        nexus.AdvanceTime(10);

        VerifyOrQuit(victimCap.mRxCount == 0);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(victimRx.GetId())->mRxFcsErr == 1);
        victimRx.Get<Mac::SubMac>().SetPcapCallback(nullptr, nullptr);
    }

    {
        Core               nexus;
        ExternalRecorder   extRec{&nexus};
        ExternalNodeConfig extCfg;
        Node              &txA   = nexus.CreateNode();
        Node              &txB   = nexus.CreateNode();
        uint32_t           extId = kInvalidNodeId;
        uint64_t           startUs;
        uint64_t           txDurA;
        uint64_t           fcsErrBefore;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txA.SetPosition(0.0f, 0.0f, 0.0f);
        txB.SetPosition(2.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txA, kTestPanId, kInProcShort, kTestChannel);
        SetupRawRadioNode(txB, kTestPanId, 0x3003, kTestChannel);

        extCfg.mX       = 5.0f;
        extCfg.mChannel = kTestChannel;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        SuccessOrQuit(nexus.SetExternalNodeRadioState(extId, kOtherChannel, 0, true));
        PrepareScheduledDataFrame(txA, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x27, false, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txA.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);
        VerifyOrQuit(extRec.mRxFrames.empty());

        SuccessOrQuit(nexus.SetExternalNodeRadioState(extId, kTestChannel, 0, false));
        PrepareScheduledDataFrame(txA, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x28, false, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txA.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);
        VerifyOrQuit(extRec.mRxFrames.empty());

        SuccessOrQuit(nexus.SetExternalNodeRadioState(extId, kTestChannel, 0, true));
        SuccessOrQuit(nexus.SetExternalNodePowered(extId, false));
        PrepareScheduledDataFrame(txA, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x29, false, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txA.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);
        VerifyOrQuit(extRec.mRxFrames.empty());

        SuccessOrQuit(nexus.SetExternalNodePowered(extId, true));
        SuccessOrQuit(nexus.StartExternalNodeEnergyScan(extId, kTestChannel, 5));
        PrepareScheduledDataFrame(txA, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x2a, false, false, 40);
        SuccessOrQuit(otPlatRadioScheduleTx(&txA.GetInstance(), nexus.GetNowMicro64() + 500));
        nexus.AdvanceTime(10);
        VerifyOrQuit(extRec.mRxFrames.empty());
        VerifyOrQuit(extRec.mScanDones.size() == 1);
        VerifyOrQuit(extRec.mScanDones[0].mMaxRssi > static_cast<int8_t>(RadioModel::kDefaultNoiseFloorDbm));

        extRec.mAutoEnhAck = true;
        extRec.mRxFrames.clear();
        fcsErrBefore = (nexus.GetKpiTracker().GetNodeKpi(extId) != nullptr)
                           ? nexus.GetKpiTracker().GetNodeKpi(extId)->mRxFcsErr
                           : 0;

        PrepareScheduledDataFrame(txA, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x2b, true, false, 16,
                                  Mac::Frame::kVersion2015);
        txDurA  = Radio::CalcFrameDurationUs(txA.mRadio.mScheduledTxFrame.GetLength());
        startUs = nexus.GetNowMicro64() + 100;
        SuccessOrQuit(otPlatRadioScheduleTx(&txA.GetInstance(), startUs));

        PrepareScheduledDataFrame(txB, kTestChannel, kTestPanId, 0x3003, kExtShort, 0x2c, false, false, 60);
        SuccessOrQuit(otPlatRadioScheduleTx(&txB.GetInstance(), startUs + txDurA + Radio::kAckTurnaroundUs + 50));

        nexus.AdvanceTime(10);

        VerifyOrQuit(extRec.mRxFrames.size() == 1);
        VerifyOrQuit(extRec.mRxFrames[0].mPsdu[2] == 0x2b);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(extId)->mRxFcsErr == fcsErrBefore);

        extRec.mRxFrames.clear();
        extRec.mAutoEnhAck = false;
        extRec.mAutoAck    = true;
        PrepareScheduledDataFrame(txA, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x2d, true, false, 16);
        txDurA  = Radio::CalcFrameDurationUs(txA.mRadio.mScheduledTxFrame.GetLength());
        startUs = nexus.GetNowMicro64() + 100;
        SuccessOrQuit(otPlatRadioScheduleTx(&txA.GetInstance(), startUs));

        PrepareScheduledDataFrame(txB, kTestChannel, kTestPanId, 0x3003, kExtShort, 0x2e, false, false, 40);
        SuccessOrQuit(otPlatRadioScheduleTx(&txB.GetInstance(), startUs + txDurA + Radio::kAckTurnaroundUs + 50));

        nexus.AdvanceTime(10);

        VerifyOrQuit(extRec.mRxFrames.size() == 1);
        VerifyOrQuit(extRec.mRxFrames[0].mPsdu[2] == 0x2d);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(extId)->mRxFcsErr == fcsErrBefore);

        extRec.mRxFrames.clear();
        txA.SetPosition(4.5f, 0.0f, 0.0f);
        txB.SetPosition(120.0f, 0.0f, 0.0f);
        PrepareScheduledDataFrame(txA, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x2f, true, false, 40);
        txDurA  = Radio::CalcFrameDurationUs(txA.mRadio.mScheduledTxFrame.GetLength());
        startUs = nexus.GetNowMicro64() + 100;
        SuccessOrQuit(otPlatRadioScheduleTx(&txA.GetInstance(), startUs));

        PrepareScheduledDataFrame(txB, kTestChannel, kTestPanId, 0x3003, kExtShort, 0x30, false, false, 1);
        {
            uint64_t txDurB = Radio::CalcFrameDurationUs(txB.mRadio.mScheduledTxFrame.GetLength());

            VerifyOrQuit(txDurA > txDurB);
            SuccessOrQuit(otPlatRadioScheduleTx(&txB.GetInstance(), startUs + txDurA + 50 - txDurB));
        }

        nexus.AdvanceTime(10);

        VerifyOrQuit(extRec.mRxFrames.size() == 1);
        VerifyOrQuit(extRec.mRxFrames[0].mPsdu[2] == 0x2f);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(extId)->mRxFcsErr == fcsErrBefore);
    }
}

static void TestTimedExternalImpairmentHook(void)
{
    Core               nexus;
    ExternalRecorder   extRec{&nexus};
    ExternalNodeConfig extCfg;
    Node              &txNode = nexus.CreateNode();
    uint32_t           extId  = kInvalidNodeId;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTimedExternalImpairmentHook");

    nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

    txNode.SetPosition(0.0f, 0.0f, 0.0f);
    SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);

    extCfg.mX       = 10.0f;
    extCfg.mChannel = kTestChannel;
    extRec.mAutoAck = true;
    SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

    nexus.SetRadioImpairmentHook(
        [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
            OT_UNUSED_VARIABLE(aPsdu);
            OT_UNUSED_VARIABLE(aContext);

            if (!aInfo.mIsAck)
            {
                aAction.mDrop = true;
            }
        });

    PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x30, true, false, 16);
    SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
    nexus.AdvanceTime(5);
    VerifyOrQuit(extRec.mRxFrames.empty());
    VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 1);

    {
        uint64_t startUs;
        uint64_t txDurUs;
        uint8_t  origByte;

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

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x31, true, false, 16);
        txDurUs  = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        origByte = txNode.mRadio.mScheduledTxFrame.GetPsdu()[txNode.mRadio.mScheduledTxFrame.GetLength() - 3];
        startUs  = nexus.GetNowMicro64() + 100;
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
        nexus.AdvanceTime(10);

        VerifyOrQuit(extRec.mRxFrames.size() == 2);
        VerifyOrQuit(extRec.mRxFrames[0].mTimestampUs == startUs);
        VerifyOrQuit(extRec.mRxFrames[0].mDeliveredUs == startUs + txDurUs + 2000);
        VerifyOrQuit(extRec.mRxFrames[1].mDeliveredUs == startUs + txDurUs + 5000);
        VerifyOrQuit(extRec.mRxFrames[0].mPsdu[extRec.mRxFrames[0].mPsdu.size() - 3] ==
                     static_cast<uint8_t>(origByte ^ 0xff));
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 2);

        extRec.mRxFrames.clear();
        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x32, false, false, 16);
        txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        startUs = nexus.GetNowMicro64() + 100;
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
        nexus.AdvanceTimeUs(100 + txDurUs + 500);
        SuccessOrQuit(nexus.SetExternalNodeRadioState(extId, kTestChannel, 0, false));
        nexus.AdvanceTime(10);
        VerifyOrQuit(extRec.mRxFrames.empty());
        SuccessOrQuit(nexus.SetExternalNodeRadioState(extId, kTestChannel, 0, true));
    }

    {
        uint64_t txAckedBefore = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked;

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

        extRec.mRxFrames.clear();
        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x33, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(extRec.mRxFrames.size() == 2);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == txAckedBefore + 1);
    }

    {
        uint64_t txNoAckBefore = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck;
        uint64_t extAckBefore  = nexus.GetKpiTracker().GetNodeKpi(extId)->mMacAckFrames;

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aPsdu);
                OT_UNUSED_VARIABLE(aContext);

                if (aInfo.mIsAck)
                {
                    aAction.mDrop = true;
                }
            });

        extRec.mRxFrames.clear();
        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x34, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(extRec.mRxFrames.size() == 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(extId)->mMacAckFrames == extAckBefore + 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == txNoAckBefore + 1);
    }

    {
        static constexpr uint16_t kMutatedAckLen = kImmAckLen + 4;

        struct AckMutateCtx
        {
            uint32_t mCount     = 0;
            bool     mClearPsdu = false;
        } mutAckCtx;

        uint64_t txAckedBefore = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked;
        uint64_t rxBytesBefore = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mRxBytes;
        uint64_t txNoAckBefore = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck;

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aAction);

                auto *c = static_cast<AckMutateCtx *>(aContext);

                if (aInfo.mIsAck && (aPsdu.size() >= kImmAckLen))
                {
                    c->mCount++;

                    if (c->mClearPsdu)
                    {
                        aPsdu.clear();
                    }
                    else
                    {
                        Radio::Frame ackFrame;

                        ackFrame.mLength = kMutatedAckLen;
                        memcpy(ackFrame.mPsdu, aPsdu.data(), kImmAckLen);
                        ackFrame.mPsdu[0] |= 0x10;
                        ackFrame.UpdateFcs();
                        aPsdu.assign(ackFrame.GetPsdu(), ackFrame.GetPsdu() + ackFrame.GetLength());
                    }
                }
            },
            &mutAckCtx);

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x35, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(mutAckCtx.mCount == 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == txAckedBefore + 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mRxBytes == rxBytesBefore + kMutatedAckLen);

        mutAckCtx.mClearPsdu = true;
        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x36, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(mutAckCtx.mCount == 2);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == txNoAckBefore + 1);
    }

    {
        struct HookMutateCtx
        {
            Core              *mCore;
            uint32_t           mExtId;
            ExternalNodeConfig mCfg;
            ExternalRecorder  *mRec;
            int                mMode;
        } mutCtx = {&nexus, extId, extCfg, &extRec, 0};

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aPsdu);
                OT_UNUSED_VARIABLE(aAction);

                auto *c = static_cast<HookMutateCtx *>(aContext);

                if (!aInfo.mIsAck && (aInfo.mRxNodeId == c->mExtId))
                {
                    switch (c->mMode)
                    {
                    case 0:
                        SuccessOrQuit(c->mCore->SetExternalNodeRadioState(c->mExtId, kTestChannel, 0, false));
                        break;
                    case 1:
                        SuccessOrQuit(c->mCore->SetExternalNodeRadioState(c->mExtId, kOtherChannel, 0, true));
                        break;
                    case 2:
                        SuccessOrQuit(c->mCore->StartExternalNodeEnergyScan(c->mExtId, kTestChannel, 2));
                        break;
                    case 3:
                        SuccessOrQuit(c->mCore->SetExternalNodePowered(c->mExtId, false));
                        SuccessOrQuit(c->mCore->SetExternalNodePowered(c->mExtId, true));
                        break;
                    case 4:
                        SuccessOrQuit(c->mCore->UnregisterExternalNode(c->mExtId));
                        SuccessOrQuit(
                            c->mCore->RegisterExternalNodeWithId(c->mExtId, c->mCfg, c->mRec->MakeCallbacks()));
                        break;
                    default:
                        break;
                    }
                }
            },
            &mutCtx);

        for (int mode = 0; mode < 5; mode++)
        {
            uint64_t noAckBefore = nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck;

            mutCtx.mMode = mode;
            SuccessOrQuit(nexus.SetExternalNodeRadioState(extId, kTestChannel, 0, true));
            extRec.mRxFrames.clear();

            PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort,
                                      static_cast<uint8_t>(0x36 + mode), true, false, 16);
            SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
            nexus.AdvanceTime(5);

            VerifyOrQuit(extRec.mRxFrames.empty());
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == noAckBefore + 1);
        }
    }

    nexus.SetRadioImpairmentHook(nullptr);
}

static void TestTimedExternalAckCancellationAndReentrancy(void)
{
    Log("---------------------------------------------------------------------------------------");
    Log("TestTimedExternalAckCancellationAndReentrancy");

    for (int abortPhase = 0; abortPhase < 2; abortPhase++)
    {
        for (int trigger = 0; trigger < 4; trigger++)
        {
            Core               nexus;
            ExternalRecorder   extRec{&nexus};
            ExternalRecorder   probeRec{&nexus};
            ExternalNodeConfig extCfg;
            ExternalNodeConfig probeCfg;
            Node              &txNode   = nexus.CreateNode();
            uint32_t           extId    = kInvalidNodeId;
            uint32_t           probeId  = kInvalidNodeId;
            int8_t             idleRssi = static_cast<int8_t>(RadioModel::kDefaultNoiseFloorDbm);
            uint64_t           txDurUs;
            uint64_t           startUs;
            uint64_t           abortOffsetUs;

            nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

            txNode.SetPosition(0.0f, 0.0f, 0.0f);
            SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);

            extCfg.mX          = 10.0f;
            extCfg.mChannel    = kTestChannel;
            extRec.mAutoEnhAck = true;
            SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

            probeCfg.mX       = 11.0f;
            probeCfg.mChannel = kTestChannel;
            probeCfg.mRxOn    = false;
            SuccessOrQuit(nexus.RegisterExternalNode(probeCfg, probeRec.MakeCallbacks(), probeId));

            PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x40, true, false, 16,
                                      Mac::Frame::kVersion2015);
            txDurUs       = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
            startUs       = nexus.GetNowMicro64() + 100;
            abortOffsetUs = (abortPhase == 0) ? 50 : (Radio::kAckTurnaroundUs + 50);

            SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), startUs));
            nexus.AdvanceTimeUs(100 + txDurUs + abortOffsetUs);

            VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase ==
                         ((abortPhase == 0) ? Radio::kTimedTxAckTurnaround : Radio::kTimedTxAckAir));
            VerifyOrQuit(txNode.mRadio.mTimedTx.mAckIsExternal);

            if (abortPhase == 1)
            {
                VerifyOrQuit(nexus.SampleExternalNodeRssi(probeId, kTestChannel) > idleRssi);
            }

            switch (trigger)
            {
            case 0:
                SuccessOrQuit(nexus.UnregisterExternalNode(extId));
                break;
            case 1:
                SuccessOrQuit(nexus.SetExternalNodePowered(extId, false));
                SuccessOrQuit(nexus.SetExternalNodePowered(extId, true));
                break;
            case 2:
                SuccessOrQuit(nexus.SetExternalNodeRadioState(extId, kOtherChannel, 0, true));
                break;
            case 3:
                SuccessOrQuit(nexus.SetExternalNodeRadioState(extId, kTestChannel, 0, false));
                break;
            default:
                break;
            }

            VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckWaitTimeout);
            VerifyOrQuit(nexus.SampleExternalNodeRssi(probeId, kTestChannel) == idleRssi);

            if (trigger != 0)
            {
                SuccessOrQuit(nexus.StartExternalNodeEnergyScan(extId, kTestChannel, 1));
            }

            nexus.AdvanceTime(5);

            VerifyOrQuit(!txNode.mRadio.IsTimedTxActive());
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 0);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 1);
        }
    }

    {
        Core               nexus;
        TestObserver       observer;
        ExternalRecorder   extRec{&nexus};
        ExternalNodeConfig extCfg;
        Node              &txNode = nexus.CreateNode();
        uint32_t           extId  = kInvalidNodeId;
        uint64_t           txDurUs;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());
        nexus.AddObserver(observer);

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);

        extCfg.mX       = 10.0f;
        extCfg.mChannel = kTestChannel;
        extCfg.mTxPower = 0;
        extRec.mAutoAck = true;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x41, true, false, 16);
        txDurUs = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTimeUs(100 + txDurUs + 50);

        VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckTurnaround);
        SuccessOrQuit(nexus.SetExternalNodeRadioState(extId, kTestChannel, -10, true));
        VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase == Radio::kTimedTxAckTurnaround);

        nexus.AdvanceTime(5);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 1);
        VerifyOrQuit(observer.mPacketEvents.size() == 2);
        VerifyOrQuit(observer.mPacketEvents[1].mIsAck);
        VerifyOrQuit(observer.mPacketEvents[1].mTxPowerDbm == -10);
        nexus.RemoveObserver(observer);
    }

    for (int abortPhase = 0; abortPhase < 2; abortPhase++)
    {
        for (int txCancelMode = 0; txCancelMode < 3; txCancelMode++)
        {
            Core               nexus;
            ExternalRecorder   extRec{&nexus};
            ExternalRecorder   probeRec{&nexus};
            ExternalNodeConfig extCfg;
            ExternalNodeConfig probeCfg;
            Node              &txNode   = nexus.CreateNode();
            Node              &otherTx  = nexus.CreateNode();
            uint32_t           txId     = txNode.GetId();
            uint32_t           extId    = kInvalidNodeId;
            uint32_t           probeId  = kInvalidNodeId;
            int8_t             idleRssi = static_cast<int8_t>(RadioModel::kDefaultNoiseFloorDbm);
            uint64_t           txDurUs;
            uint64_t           abortOffsetUs;

            nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

            txNode.SetPosition(0.0f, 0.0f, 0.0f);
            otherTx.SetPosition(0.0f, 0.0f, 0.0f);
            SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);
            SetupRawRadioNode(otherTx, kTestPanId, 0x3003, kTestChannel);

            extCfg.mX          = 10.0f;
            extCfg.mChannel    = kTestChannel;
            extRec.mAutoEnhAck = true;
            SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

            probeCfg.mX       = 11.0f;
            probeCfg.mChannel = kTestChannel;
            probeCfg.mRxOn    = false;
            SuccessOrQuit(nexus.RegisterExternalNode(probeCfg, probeRec.MakeCallbacks(), probeId));

            PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x42, true, false, 16,
                                      Mac::Frame::kVersion2015);
            txDurUs       = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
            abortOffsetUs = (abortPhase == 0) ? 50 : (Radio::kAckTurnaroundUs + 50);

            SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
            nexus.AdvanceTimeUs(100 + txDurUs + abortOffsetUs);

            switch (txCancelMode)
            {
            case 0:
                SuccessOrQuit(otPlatRadioDisable(&txNode.GetInstance()));
                break;
            case 1:
                SuccessOrQuit(nexus.SetNodePowered(txId, false));
                break;
            case 2:
                SuccessOrQuit(nexus.RemoveNode(txId));
                break;
            default:
                break;
            }

            VerifyOrQuit(nexus.SampleExternalNodeRssi(probeId, kTestChannel) == idleRssi);

            extRec.mRxFrames.clear();
            extRec.mAutoEnhAck = false;
            extRec.mAutoAck    = true;
            PrepareScheduledDataFrame(otherTx, kTestChannel, kTestPanId, 0x3003, kExtShort, 0x43, true, false, 16);
            SuccessOrQuit(otPlatRadioScheduleTx(&otherTx.GetInstance(), nexus.GetNowMicro64() + 100));
            nexus.AdvanceTime(5);

            VerifyOrQuit(extRec.mRxFrames.size() == 1);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(otherTx.GetId())->mTxAcked == 1);
        }
    }

    for (int mode = 0; mode < 7; mode++)
    {
        struct TimedRxReentrantCtx
        {
            Core              *mCore     = nullptr;
            uint32_t           mTxNodeId = kInvalidNodeId;
            ExternalNodeConfig mCfg;
            ExternalRecorder  *mReplacementRec = nullptr;
            int                mMode           = 0;
            uint32_t           mRxCount        = 0;
        } ctx;

        Core                  nexus;
        ExternalRecorder      replacementRec{&nexus};
        ExternalNodeConfig    extCfg;
        ExternalNodeCallbacks cb;
        Node                 &txNode = nexus.CreateNode();
        uint32_t              extId  = kInvalidNodeId;
        bool                  ackReq = (mode != 6);

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);

        extCfg.mX       = 10.0f;
        extCfg.mChannel = kTestChannel;

        ctx.mCore           = &nexus;
        ctx.mTxNodeId       = txNode.GetId();
        ctx.mCfg            = extCfg;
        ctx.mReplacementRec = &replacementRec;
        ctx.mMode           = mode;

        cb.mContext   = &ctx;
        cb.mOnRadioRx = [](uint32_t aNodeId, const ExternalRadioRxFrame &aRxFrame, ExternalRadioAck &aOutAck,
                           void *aContext) {
            auto *c = static_cast<TimedRxReentrantCtx *>(aContext);

            c->mRxCount++;

            if (aRxFrame.mLength >= 3)
            {
                ExternalRecorder::BuildImmAck(aRxFrame.mPsdu[2], aOutAck);
            }

            switch (c->mMode)
            {
            case 0:
                SuccessOrQuit(c->mCore->UnregisterExternalNode(aNodeId));
                SuccessOrQuit(
                    c->mCore->RegisterExternalNodeWithId(aNodeId, c->mCfg, c->mReplacementRec->MakeCallbacks()));
                break;
            case 1:
                SuccessOrQuit(c->mCore->SetExternalNodePowered(aNodeId, false));
                SuccessOrQuit(c->mCore->SetExternalNodePowered(aNodeId, true));
                break;
            case 2:
                SuccessOrQuit(c->mCore->SetExternalNodeRadioState(aNodeId, kOtherChannel, 0, true));
                break;
            case 3:
                SuccessOrQuit(c->mCore->SetExternalNodeRadioState(aNodeId, kTestChannel, 0, false));
                break;
            case 4:
                SuccessOrQuit(c->mCore->StartExternalNodeEnergyScan(aNodeId, kTestChannel, 2));
                break;
            case 5:
            case 6:
                SuccessOrQuit(c->mCore->SetNodePowered(c->mTxNodeId, false));
                SuccessOrQuit(c->mCore->SetNodePowered(c->mTxNodeId, true));
                break;
            default:
                break;
            }
        };

        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, cb, extId));
        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort,
                                  static_cast<uint8_t>(0x50 + mode), ackReq, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(ctx.mRxCount == 1);
        VerifyOrQuit(replacementRec.mRxFrames.empty());
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 0);

        if ((mode == 5) || (mode == 6))
        {
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 0);
            VerifyOrQuit(txNode.mRadio.mState == Radio::kStateSleep);
        }
        else
        {
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 1);
        }
    }

    {
        struct SiblingTimedMutateCtx
        {
            Core    *mCore     = nullptr;
            uint32_t mAckExtId = kInvalidNodeId;
            uint32_t mRxCount  = 0;
        } siblingCtx;

        Core                  nexus;
        ExternalRecorder      ackRec{&nexus};
        ExternalNodeConfig    extCfg;
        ExternalNodeCallbacks siblingCb;
        Node                 &txNode = nexus.CreateNode();
        uint32_t              ackId  = kInvalidNodeId;
        uint32_t              sibId  = kInvalidNodeId;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);

        extCfg.mX       = 10.0f;
        extCfg.mChannel = kTestChannel;
        ackRec.mAutoAck = true;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, ackRec.MakeCallbacks(), ackId));

        siblingCtx.mCore     = &nexus;
        siblingCtx.mAckExtId = ackId;
        siblingCb.mContext   = &siblingCtx;
        siblingCb.mOnRadioRx = [](uint32_t aNodeId, const ExternalRadioRxFrame &aRxFrame, ExternalRadioAck &aOutAck,
                                  void *aContext) {
            OT_UNUSED_VARIABLE(aNodeId);
            OT_UNUSED_VARIABLE(aRxFrame);
            OT_UNUSED_VARIABLE(aOutAck);

            auto *c = static_cast<SiblingTimedMutateCtx *>(aContext);

            c->mRxCount++;
            SuccessOrQuit(c->mCore->SetExternalNodePowered(c->mAckExtId, false));
            SuccessOrQuit(c->mCore->SetExternalNodePowered(c->mAckExtId, true));
        };

        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, siblingCb, sibId));

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x58, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(ackRec.mRxFrames.size() == 1);
        VerifyOrQuit(siblingCtx.mRxCount == 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 0);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 1);
    }

    for (int obsMode = 0; obsMode < 2; obsMode++)
    {
        Core               nexus;
        TestObserver       observer;
        ExternalRecorder   extRec{&nexus};
        ExternalNodeConfig extCfg;
        Node              &txNode = nexus.CreateNode();
        uint32_t           extId  = kInvalidNodeId;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);

        extCfg.mX       = 10.0f;
        extCfg.mChannel = kTestChannel;
        extRec.mAutoAck = true;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        observer.mCore = &nexus;

        if (obsMode == 0)
        {
            observer.mUnregisterOnPacketNodeId = extId;
            observer.mUnregisterOnAck          = true;
        }
        else
        {
            observer.mPowerOffNodeOnPacketId = txNode.GetId();
            observer.mPowerOffOnAck          = true;
        }

        nexus.AddObserver(observer);

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x59, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        if (obsMode == 0)
        {
            VerifyOrQuit(!nexus.HasExternalNode(extId));
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 0);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 1);
        }
        else
        {
            VerifyOrQuit(!txNode.IsPowered());
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 0);
            VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 0);
            SuccessOrQuit(nexus.StartExternalNodeEnergyScan(extId, kTestChannel, 1));
            nexus.AdvanceTime(2);
            VerifyOrQuit(extRec.mScanDones.size() == 1);
        }

        nexus.RemoveObserver(observer);
    }

    {
        struct AckHookDisableTxCtx
        {
            Node *mTxNode = nullptr;
            bool  mFired  = false;
        } hookCtx;

        Core               nexus;
        ExternalRecorder   extRec{&nexus};
        ExternalNodeConfig extCfg;
        Node              &txNode = nexus.CreateNode();
        uint32_t           extId  = kInvalidNodeId;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);

        extCfg.mX       = 10.0f;
        extCfg.mChannel = kTestChannel;
        extRec.mAutoAck = true;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        hookCtx.mTxNode = &txNode;
        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aPsdu);
                OT_UNUSED_VARIABLE(aAction);

                auto *c = static_cast<AckHookDisableTxCtx *>(aContext);

                if (aInfo.mIsAck)
                {
                    c->mFired = true;
                    SuccessOrQuit(otPlatRadioDisable(&c->mTxNode->GetInstance()));
                    SuccessOrQuit(otPlatRadioEnable(&c->mTxNode->GetInstance()));
                }
            },
            &hookCtx);

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x5a, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(hookCtx.mFired);
        VerifyOrQuit(txNode.mRadio.mState == Radio::kStateSleep);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 0);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 0);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mRxOk == 0);

        nexus.SetRadioImpairmentHook(nullptr);
    }

    for (int peerMutMode = 0; peerMutMode < 3; peerMutMode++)
    {
        struct MutateInProcAckPeerCtx
        {
            Node    *mPeer    = nullptr;
            int      mMode    = 0;
            uint32_t mRxCount = 0;
        } peerMutCtx;

        Core                  nexus;
        ExternalNodeConfig    extCfg;
        ExternalNodeCallbacks cb;
        Node                 &txNode = nexus.CreateNode();
        Node                 &rxPeer = nexus.CreateNode();
        SubMacRxCapture       peerCap;
        uint32_t              extId = kInvalidNodeId;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        rxPeer.SetPosition(5.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);
        SetupRawRadioNode(rxPeer, kTestPanId, 0x5005, kTestChannel);
        rxPeer.Get<Mac::SubMac>().SetPcapCallback(HandleSubMacPcap, &peerCap);

        extCfg.mX        = 6.0f;
        extCfg.mChannel  = kTestChannel;
        peerMutCtx.mPeer = &rxPeer;
        peerMutCtx.mMode = peerMutMode;
        cb.mContext      = &peerMutCtx;
        cb.mOnRadioRx    = [](uint32_t aNodeId, const ExternalRadioRxFrame &aRxFrame, ExternalRadioAck &aOutAck,
                           void *aContext) {
            OT_UNUSED_VARIABLE(aNodeId);
            OT_UNUSED_VARIABLE(aRxFrame);
            OT_UNUSED_VARIABLE(aOutAck);

            auto *c = static_cast<MutateInProcAckPeerCtx *>(aContext);

            c->mRxCount++;

            if (c->mMode == 0)
            {
                SuccessOrQuit(otPlatRadioSleep(&c->mPeer->GetInstance()));
            }
            else if (c->mMode == 1)
            {
                SuccessOrQuit(otPlatRadioReceive(&c->mPeer->GetInstance(), kOtherChannel));
            }
            else
            {
                SuccessOrQuit(otPlatRadioEnergyScan(&c->mPeer->GetInstance(), kTestChannel, 2));
            }
        };

        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, cb, extId));
        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, 0x5005,
                                  static_cast<uint8_t>(0x60 + peerMutMode), true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(peerMutCtx.mRxCount == 1);
        VerifyOrQuit(peerCap.mRxCount == 0);
        VerifyOrQuit(!rxPeer.mRadio.IsAckTxBusy());
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 0);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 1);

        rxPeer.Get<Mac::SubMac>().SetPcapCallback(nullptr, nullptr);
    }

    {
        Core               nexus;
        ExternalRecorder   extRec{&nexus};
        ExternalNodeConfig extCfg;
        Node              *txNode = nullptr;
        uint32_t           extId  = kInvalidNodeId;

        SuccessOrQuit(nexus.SetStartTimeUs(NumericLimits<uint64_t>::kMax - 500ULL));
        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode = &nexus.CreateNode();
        txNode->SetPosition(0.0f, 0.0f, 0.0f);
        SetupRawRadioNode(*txNode, kTestPanId, kInProcShort, kTestChannel);

        extCfg.mX       = 10.0f;
        extCfg.mChannel = kTestChannel;
        extRec.mAutoAck = true;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        PrepareScheduledDataFrame(*txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x5b, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode->GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(10);

        VerifyOrQuit(nexus.GetNowMicro64() == NumericLimits<uint64_t>::kMax);
        VerifyOrQuit(extRec.mRxFrames.size() == 1);
        VerifyOrQuit(extRec.mRxFrames[0].mDeliveredUs == NumericLimits<uint64_t>::kMax);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode->GetId())->mTxAcked == 1);

        extRec.mAutoAck = false;
        PrepareScheduledDataFrame(*txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort, 0x5c, true, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode->GetInstance(), NumericLimits<uint64_t>::kMax));
        nexus.AdvanceTime(10);

        VerifyOrQuit(extRec.mRxFrames.size() == 2);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode->GetId())->mTxNoAck == 1);
    }

    for (int ackPhase = 0; ackPhase < 2; ackPhase++)
    {
        Core               nexus;
        ExternalRecorder   extRec{&nexus};
        ExternalNodeConfig extCfg;
        Node              &txNode = nexus.CreateNode();
        uint32_t           extId  = kInvalidNodeId;
        uint64_t           txDurUs;
        uint64_t           ackDurUs;
        uint64_t           disableAtUs;

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);

        extCfg.mX              = 10.0f;
        extCfg.mChannel        = kTestChannel;
        extCfg.mInfraIfEnabled = true;
        extRec.mAutoAck        = true;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, extRec.MakeCallbacks(), extId));

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort,
                                  static_cast<uint8_t>(0x64 + ackPhase), true, false, 16);
        txDurUs  = Radio::CalcFrameDurationUs(txNode.mRadio.mScheduledTxFrame.GetLength());
        ackDurUs = Radio::CalcFrameDurationUs(kImmAckLen);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));

        disableAtUs = (ackPhase == 0) ? (100 + txDurUs + (Radio::kAckTurnaroundUs / 2))
                                      : (100 + txDurUs + Radio::kAckTurnaroundUs + (ackDurUs / 2));
        nexus.AdvanceTimeUs(disableAtUs);

        VerifyOrQuit(txNode.mRadio.mTimedTx.mPhase ==
                     ((ackPhase == 0) ? Radio::kTimedTxAckTurnaround : Radio::kTimedTxAckAir));
        SuccessOrQuit(nexus.SetExternalNodeInfraIfEnabled(extId, false));

        nexus.AdvanceTime(5);

        VerifyOrQuit(!txNode.mRadio.IsTimedTxActive());
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxAcked == 1);
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(txNode.GetId())->mTxNoAck == 0);
    }

    for (int resetMode = 0; resetMode < 2; resetMode++)
    {
        struct ResetInTimedRxCtx
        {
            Core             *mCore         = nullptr;
            ExternalRecorder *mPostResetRec = nullptr;
            uint32_t          mRxCount      = 0;
            bool              mProvideAck   = false;
        } resetCtx;

        Core                  nexus;
        ExternalRecorder      siblingRec{&nexus};
        ExternalRecorder      postResetRec{&nexus};
        ExternalNodeConfig    extCfg;
        ExternalNodeCallbacks resetCb;
        Node                 &txNode    = nexus.CreateNode();
        uint32_t              extReset  = kInvalidNodeId;
        uint32_t              extSecond = kInvalidNodeId;
        bool                  ackReq    = (resetMode != 0);

        nexus.GetRadioModel().SetParams(MakeDeterministicTimedParams());

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        SetupRawRadioNode(txNode, kTestPanId, kInProcShort, kTestChannel);

        extCfg.mX              = 10.0f;
        extCfg.mChannel        = kTestChannel;
        resetCtx.mCore         = &nexus;
        resetCtx.mPostResetRec = &postResetRec;
        resetCtx.mProvideAck   = ackReq;
        resetCb.mContext       = &resetCtx;
        resetCb.mOnRadioRx     = [](uint32_t aNodeId, const ExternalRadioRxFrame &aRxFrame, ExternalRadioAck &aOutAck,
                                void *aContext) {
            auto              *c = static_cast<ResetInTimedRxCtx *>(aContext);
            ExternalNodeConfig newExtCfg;
            uint32_t           newExtId = kInvalidNodeId;

            OT_UNUSED_VARIABLE(aNodeId);

            c->mRxCount++;

            if (c->mProvideAck && (aRxFrame.mLength >= 3))
            {
                ExternalRecorder::BuildImmAck(aRxFrame.mPsdu[2], aOutAck);
            }

            c->mCore->Reset();

            {
                Node &newNode = c->mCore->CreateNode();

                newNode.SetPosition(0.0f, 0.0f, 0.0f);
                SetupRawRadioNode(newNode, kTestPanId, kInProcShort, kTestChannel);
            }

            newExtCfg.mX       = 10.0f;
            newExtCfg.mChannel = kTestChannel;
            SuccessOrQuit(c->mCore->RegisterExternalNode(newExtCfg, c->mPostResetRec->MakeCallbacks(), newExtId));
        };

        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, resetCb, extReset));
        extCfg.mX = 12.0f;
        SuccessOrQuit(nexus.RegisterExternalNode(extCfg, siblingRec.MakeCallbacks(), extSecond));

        nexus.SetRadioImpairmentHook(
            [](const RadioPacketInfo &aInfo, std::vector<uint8_t> &aPsdu, PacketAction &aAction, void *aContext) {
                OT_UNUSED_VARIABLE(aInfo);
                OT_UNUSED_VARIABLE(aPsdu);
                OT_UNUSED_VARIABLE(aContext);

                aAction.mDuplicate        = true;
                aAction.mDuplicateDelayUs = 0;
            });

        PrepareScheduledDataFrame(txNode, kTestChannel, kTestPanId, kInProcShort, kExtShort,
                                  static_cast<uint8_t>(0x66 + resetMode), ackReq, false, 16);
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), nexus.GetNowMicro64() + 100));
        nexus.AdvanceTime(5);

        VerifyOrQuit(resetCtx.mRxCount == 1);
        VerifyOrQuit(siblingRec.mRxFrames.empty());
        VerifyOrQuit(postResetRec.mRxFrames.empty());
        VerifyOrQuit(nexus.FindNodeById(0) != nullptr);
        VerifyOrQuit(!nexus.FindNodeById(0)->mRadio.IsTimedTxActive());
        VerifyOrQuit(nexus.GetKpiTracker().GetNodeKpi(0) == nullptr);
    }
}
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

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
    ot::Nexus::TestExternalInfraIfConfigAndErrors();
    ot::Nexus::TestExternalInfraIfBridgingAndPcap();
    ot::Nexus::TestExternalInfraIfImpairmentAndLinkModel();
    ot::Nexus::TestExternalInfraIfReentrancy();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    ot::Nexus::TestTimedExternalRxAndAckTurnaround();
    ot::Nexus::TestTimedExternalInterferenceAndHalfDuplex();
    ot::Nexus::TestTimedExternalImpairmentHook();
    ot::Nexus::TestTimedExternalAckCancellationAndReentrancy();
#endif
    printf("All tests passed\n");
    return 0;
}
