/*
 *  Copyright (c) 2024, The OpenThread Authors.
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

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <csignal>
#include <cstdio>
#include <map>
#include <vector>

#include <openthread/link.h>
#include <openthread/link_raw.h>
#include <openthread/platform/radio.h>

#include "common/error.hpp"
#include "lib/hdlc/hdlc.hpp"
#include "lib/platform/exit_code.h"
#include "lib/spinel/openthread-spinel-config.h"
#include "mac/mac_frame.hpp"
#include "mac/mac_types.hpp"

#include "fake_coprocessor_platform.hpp"
#include "fake_platform.hpp"

using namespace ot;

using ::testing::AnyNumber;
using ::testing::Truly;

static uint32_t sHostFrameCounter = 0;

// Overrides the weak definition in `fake_coprocessor_platform.cpp` to catch
// `RadioSpinel` reading the frame counter of a null instance.
uint32_t otLinkGetFrameCounter(otInstance *aInstance)
{
    EXPECT_NE(aInstance, nullptr);

    return sHostFrameCounter;
}

TEST(RadioSpinelTransmit, shouldPassDesiredTxPowerToRadioPlatform)
{
    class MockPlatform : public FakeCoprocessorPlatform
    {
    public:
        MOCK_METHOD(otError, Transmit, (otRadioFrame * aFrame), (override));
    };

    MockPlatform platform;

    constexpr Mac::PanId kSrcPanId  = 0x1234;
    constexpr Mac::PanId kDstPanId  = 0x4321;
    constexpr uint8_t    kDstAddr[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    constexpr uint16_t   kSrcAddr   = 0xac00;
    constexpr int8_t     kTxPower   = 100;

    uint8_t      frameBuffer[OT_RADIO_FRAME_MAX_SIZE];
    Mac::TxFrame txFrame{};

    txFrame.mPsdu = frameBuffer;

    {
        Mac::TxFrame::BuildInfo buildInfo;

        buildInfo.mType    = Mac::Frame::kTypeData;
        buildInfo.mVersion = Mac::Frame::kVersion2006;
        buildInfo.mAddrs.mSource.SetShort(kSrcAddr);
        buildInfo.mAddrs.mDestination.SetExtended(kDstAddr);
        buildInfo.mPanIds.SetSource(kSrcPanId);
        buildInfo.mPanIds.SetDestination(kDstPanId);
        buildInfo.mSecurityLevel = Mac::Frame::kSecurityEncMic32;

        txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    }

    txFrame.mInfo.mTxInfo.mTxPower = kTxPower;
    txFrame.mChannel               = 11;

    EXPECT_CALL(platform, Transmit(Truly([](otRadioFrame *aFrame) -> bool {
                    Mac::Frame &frame = *static_cast<Mac::Frame *>(aFrame);
                    return frame.mInfo.mTxInfo.mTxPower == kTxPower;
                })))
        .Times(1);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Transmit(txFrame), kErrorNone);

    platform.GoInMs(1000);
}

TEST(RadioSpinelTransmit, shouldCauseSwitchingToRxChannelAfterTxDone)
{
    FakeCoprocessorPlatform platform;

    constexpr Mac::PanId kSrcPanId  = 0x1234;
    constexpr Mac::PanId kDstPanId  = 0x4321;
    constexpr uint8_t    kDstAddr[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    constexpr uint16_t   kSrcAddr   = 0xac00;
    constexpr int8_t     kTxPower   = 100;

    uint8_t      frameBuffer[OT_RADIO_FRAME_MAX_SIZE];
    Mac::TxFrame txFrame{};

    txFrame.mPsdu = frameBuffer;

    {
        Mac::TxFrame::BuildInfo buildInfo;

        buildInfo.mType    = Mac::Frame::kTypeData;
        buildInfo.mVersion = Mac::Frame::kVersion2006;
        buildInfo.mAddrs.mSource.SetShort(kSrcAddr);
        buildInfo.mAddrs.mDestination.SetExtended(kDstAddr);
        buildInfo.mPanIds.SetSource(kSrcPanId);
        buildInfo.mPanIds.SetDestination(kDstPanId);
        buildInfo.mSecurityLevel = Mac::Frame::kSecurityEncMic32;

        txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    }

    txFrame.mInfo.mTxInfo.mTxPower              = kTxPower;
    txFrame.mChannel                            = 11;
    txFrame.mInfo.mTxInfo.mRxChannelAfterTxDone = 25;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Transmit(txFrame), kErrorNone);
    platform.GoInMs(1000);
    EXPECT_EQ(platform.GetReceiveChannel(), 25);
}

TEST(RadioSpinelTransmit, shouldSkipCsmaCaWhenDisabled)
{
    class MockPlatform : public FakeCoprocessorPlatform
    {
    public:
        MOCK_METHOD(otError, Transmit, (otRadioFrame * aFrame), (override));
        MOCK_METHOD(otError, Receive, (uint8_t aChannel), (override));
    };

    MockPlatform platform;

    constexpr Mac::PanId kSrcPanId  = 0x1234;
    constexpr Mac::PanId kDstPanId  = 0x4321;
    constexpr uint8_t    kDstAddr[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    constexpr uint16_t   kSrcAddr   = 0xac00;
    constexpr int8_t     kTxPower   = 100;

    uint8_t      frameBuffer[OT_RADIO_FRAME_MAX_SIZE];
    Mac::TxFrame txFrame{};

    txFrame.mPsdu = frameBuffer;

    {
        Mac::TxFrame::BuildInfo buildInfo;

        buildInfo.mType    = Mac::Frame::kTypeData;
        buildInfo.mVersion = Mac::Frame::kVersion2006;
        buildInfo.mAddrs.mSource.SetShort(kSrcAddr);
        buildInfo.mAddrs.mDestination.SetExtended(kDstAddr);
        buildInfo.mPanIds.SetSource(kSrcPanId);
        buildInfo.mPanIds.SetDestination(kDstPanId);
        buildInfo.mSecurityLevel = Mac::Frame::kSecurityEncMic32;

        txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    }

    txFrame.mInfo.mTxInfo.mCsmaCaEnabled = false;
    txFrame.mChannel                     = 11;

    EXPECT_CALL(platform, Transmit(Truly([](otRadioFrame *aFrame) -> bool {
                    Mac::Frame &frame = *static_cast<Mac::Frame *>(aFrame);
                    return frame.mInfo.mTxInfo.mCsmaCaEnabled == false;
                })))
        .Times(1);

    EXPECT_CALL(platform, Receive).Times(AnyNumber());
    // Receive(11) will be called exactly once to prepare for TX because the fake platform doesn't support sleep-to-tx
    // capability.
    EXPECT_CALL(platform, Receive(11)).Times(1);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Transmit(txFrame), kErrorNone);

    platform.GoInMs(1000);
}

TEST(RadioSpinelTransmit, shouldPerformCsmaCaWhenEnabled)
{
    class MockPlatform : public FakeCoprocessorPlatform
    {
    public:
        MOCK_METHOD(otError, Transmit, (otRadioFrame * aFrame), (override));
        MOCK_METHOD(otError, Receive, (uint8_t aChannel), (override));
    };

    MockPlatform platform;

    constexpr Mac::PanId kSrcPanId  = 0x1234;
    constexpr Mac::PanId kDstPanId  = 0x4321;
    constexpr uint8_t    kDstAddr[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    constexpr uint16_t   kSrcAddr   = 0xac00;
    constexpr int8_t     kTxPower   = 100;

    uint8_t      frameBuffer[OT_RADIO_FRAME_MAX_SIZE];
    Mac::TxFrame txFrame{};

    txFrame.mPsdu = frameBuffer;

    {
        Mac::TxFrame::BuildInfo buildInfo;

        buildInfo.mType    = Mac::Frame::kTypeData;
        buildInfo.mVersion = Mac::Frame::kVersion2006;
        buildInfo.mAddrs.mSource.SetShort(kSrcAddr);
        buildInfo.mAddrs.mDestination.SetExtended(kDstAddr);
        buildInfo.mPanIds.SetSource(kSrcPanId);
        buildInfo.mPanIds.SetDestination(kDstPanId);
        buildInfo.mSecurityLevel = Mac::Frame::kSecurityEncMic32;

        txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    }

    txFrame.mInfo.mTxInfo.mCsmaCaEnabled   = true;
    txFrame.mInfo.mTxInfo.mMaxCsmaBackoffs = 1;
    txFrame.mChannel                       = 11;

    EXPECT_CALL(platform, Transmit(Truly([](otRadioFrame *aFrame) -> bool {
                    Mac::Frame &frame = *static_cast<Mac::Frame *>(aFrame);
                    return frame.mInfo.mTxInfo.mCsmaCaEnabled == true;
                })))
        .Times(1);

    // The fake platform needs one Receive(11) call to prepare for TX (no sleep-to-tx support).
    // The normal radio build requires another call for software CSMA backoff. Multi-PAN RCP disables this backoff.
#if OPENTHREAD_CONFIG_MULTIPAN_RCP_ENABLE
    EXPECT_CALL(platform, Receive(11)).Times(1);
#else
    EXPECT_CALL(platform, Receive(11)).Times(2);
#endif

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Transmit(txFrame), kErrorNone);

    platform.GoInMs(1000);
}

TEST(RadioSpinelTransmit, shouldNotCauseSwitchingToRxAfterTxDoneIfNotRxOnWhenIdle)
{
    FakeCoprocessorPlatform platform;

    constexpr Mac::PanId kSrcPanId  = 0x1234;
    constexpr Mac::PanId kDstPanId  = 0x4321;
    constexpr uint8_t    kDstAddr[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    constexpr uint16_t   kSrcAddr   = 0xac00;
    constexpr int8_t     kTxPower   = 100;

    uint8_t      frameBuffer[OT_RADIO_FRAME_MAX_SIZE];
    Mac::TxFrame txFrame{};

    txFrame.mPsdu = frameBuffer;

    {
        Mac::TxFrame::BuildInfo buildInfo;

        buildInfo.mType    = Mac::Frame::kTypeData;
        buildInfo.mVersion = Mac::Frame::kVersion2006;
        buildInfo.mAddrs.mSource.SetShort(kSrcAddr);
        buildInfo.mAddrs.mDestination.SetExtended(kDstAddr);
        buildInfo.mPanIds.SetSource(kSrcPanId);
        buildInfo.mPanIds.SetDestination(kDstPanId);
        buildInfo.mSecurityLevel = Mac::Frame::kSecurityEncMic32;

        txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    }

    txFrame.mInfo.mTxInfo.mTxPower              = kTxPower;
    txFrame.mChannel                            = 11;
    txFrame.mInfo.mTxInfo.mRxChannelAfterTxDone = 25;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Receive(11), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetRxOnWhenIdle(false), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Transmit(txFrame), kErrorNone);
    platform.GoInMs(1000);
    EXPECT_EQ(platform.GetReceiveChannel(), 11);
}

#if OPENTHREAD_SPINEL_CONFIG_RCP_IMM_ACK_FCS_COMPATIBILITY_WORKAROUND_ENABLE
TEST(RadioSpinelTransmit, shouldIncludeFcsInImmAckReportedWithoutFcs)
{
    class ImmAckPlatform : public FakeCoprocessorPlatform
    {
    public:
        otError Transmit(otRadioFrame *aFrame) override
        {
            mTxFrame = aFrame;
            otPlatRadioTxStarted(FakePlatform::CurrentInstance(), aFrame);

            return OT_ERROR_NONE;
        }

        void ReportTxDoneWithImmAck(uint16_t aAckLength)
        {
            uint8_t      ackPsdu[OT_RADIO_FRAME_MAX_SIZE] = {0x02, 0x00, mTxFrame->mPsdu[2]};
            otRadioFrame ackFrame{};

            ackFrame.mPsdu    = ackPsdu;
            ackFrame.mLength  = aAckLength;
            ackFrame.mChannel = mTxFrame->mChannel;

            otPlatRadioTxDone(FakePlatform::CurrentInstance(), mTxFrame, &ackFrame, OT_ERROR_NONE);
        }

        otRadioFrame *mTxFrame = nullptr;
    };

    struct TxDoneResult
    {
        Error    mTxError;
        uint16_t mAckLength;
        Error    mAckParseError;
        bool     mAckParsedFully;
        uint8_t  mAckType;
        uint8_t  mAckSequenceNum;
    };

    static constexpr uint8_t  kSequenceNum  = 0x5a;
    static constexpr uint16_t kAckLengths[] = {Mac::Frame::GetImmAckLength() - sizeof(uint16_t),
                                               Mac::Frame::GetImmAckLength()};

    static TxDoneResult sResult;

    ImmAckPlatform               platform;
    Spinel::RadioSpinelCallbacks callbacks{};
    uint8_t                      frameBuffer[OT_RADIO_FRAME_MAX_SIZE]{};
    Mac::TxFrame                 txFrame{};

    callbacks.mReceiveDone    = [](otInstance *, otRadioFrame *, Error) {};
    callbacks.mEnergyScanDone = [](otInstance *, int8_t) {};
    callbacks.mTxStarted      = [](otInstance *, otRadioFrame *) {};
    callbacks.mTransmitDone   = [](otInstance *, otRadioFrame *, otRadioFrame *aAckFrame, Error aError) {
        Mac::RxFrame::ParseInfo ackFrameInfo;

        sResult.mTxError = aError;

        if (aAckFrame != nullptr)
        {
            sResult.mAckLength = aAckFrame->mLength;
            sResult.mAckParseError =
                ackFrameInfo.ParseFrom(*static_cast<Mac::RxFrame *>(aAckFrame), Mac::Frame::kParseFully);
            sResult.mAckParsedFully = ackFrameInfo.mParsedFully;
            sResult.mAckType        = ackFrameInfo.mType;
            sResult.mAckSequenceNum = ackFrameInfo.mSequenceNum;
        }
    };

    txFrame.mPsdu = frameBuffer;

    {
        Mac::TxFrame::BuildInfo buildInfo;
        Mac::TxFrame::ParseInfo frameInfo;
        constexpr uint8_t       kDstAddr[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};

        buildInfo.mType    = Mac::Frame::kTypeData;
        buildInfo.mVersion = Mac::Frame::kVersion2006;
        buildInfo.mAddrs.mSource.SetShort(0xac00);
        buildInfo.mAddrs.mDestination.SetExtended(kDstAddr);
        buildInfo.mPanIds.SetSource(0x1234);
        buildInfo.mPanIds.SetDestination(0x4321);
        buildInfo.mSecurityLevel = Mac::Frame::kSecurityNone;

        txFrame.PrepareHeadersWithEmptyPayload(buildInfo);

        ASSERT_EQ(frameInfo.ParseFrom(txFrame, Mac::Frame::kParseFully), kErrorNone);
        frameInfo.WriteSequenceNum(kSequenceNum);
    }

    txFrame.mChannel = 11;

    platform.mRadioSpinel.SetCallbacks(callbacks);
    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    // An Imm-Ack reported without the FCS, then a compliant Imm-Ack.

    for (uint16_t ackLength : kAckLengths)
    {
        sResult           = {};
        sResult.mTxError  = kErrorFailed;
        platform.mTxFrame = nullptr;

        ASSERT_EQ(platform.mRadioSpinel.Transmit(txFrame), kErrorNone);
        platform.GoInMs(1);
        ASSERT_NE(platform.mTxFrame, nullptr);

        platform.ReportTxDoneWithImmAck(ackLength);
        platform.GoInMs(1);
        platform.mRadioSpinel.Process(nullptr);

        EXPECT_EQ(sResult.mTxError, kErrorNone);
        EXPECT_EQ(sResult.mAckLength, Mac::Frame::GetImmAckLength());
        EXPECT_EQ(sResult.mAckParseError, kErrorNone);
        EXPECT_TRUE(sResult.mAckParsedFully);
        EXPECT_EQ(sResult.mAckType, Mac::Frame::kTypeAck);
        EXPECT_EQ(sResult.mAckSequenceNum, kSequenceNum);
    }
}
#endif

TEST(RadioSpinelReceiveAt, shouldReceiveAtGivenRadioTime)
{
    class MockPlatform : public FakeCoprocessorPlatform
    {
    public:
        MOCK_METHOD(otError, ReceiveAt, (uint8_t aChannel, otRadioTime32 aStart, uint32_t aDuration), (override));
    };

    constexpr uint64_t kInitialNow = 50000;
    constexpr uint64_t kWhen       = 150000;
    constexpr uint32_t kDuration   = 10000;
    constexpr uint8_t  kChannel    = 11;

    MockPlatform platform;

    ON_CALL(platform, ReceiveAt)
        .WillByDefault([&platform](uint8_t aChannel, otRadioTime32 aStart, uint32_t aDuration) -> otError {
            return platform.FakePlatform::ReceiveAt(aChannel, aStart, aDuration);
        });

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetRxOnWhenIdle(false), kErrorNone);

    platform.GoInUs(kInitialNow);
    ASSERT_EQ(platform.GetNow(), kInitialNow);

    EXPECT_CALL(platform, ReceiveAt(kChannel, static_cast<otRadioTime32>(kWhen), kDuration)).Times(1);

    ASSERT_EQ(platform.mRadioSpinel.ReceiveAt(kWhen, kDuration, kChannel), kErrorNone);
    EXPECT_EQ(platform.GetReceiveChannel(), 0);

    platform.GoInUs(kWhen - kInitialNow);
    EXPECT_EQ(platform.GetReceiveChannel(), 0);

    platform.GoInUs(1);
    EXPECT_EQ(platform.GetReceiveChannel(), kChannel);

    platform.GoInUs(kDuration - 1);
    EXPECT_EQ(platform.GetReceiveChannel(), kChannel);

    platform.GoInUs(1);
    EXPECT_EQ(platform.GetReceiveChannel(), 0);
}

TEST(RadioSpinelReceiveAt, shouldHandleRadioTime32Rollover)
{
    class MockPlatform : public FakeCoprocessorPlatform
    {
    public:
        MOCK_METHOD(otError, ReceiveAt, (uint8_t aChannel, otRadioTime32 aStart, uint32_t aDuration), (override));
    };

    constexpr uint64_t kBeforeRollover = 0xffffd8f0ULL;
    constexpr uint64_t kAfterRollover  = 0x100002710ULL;
    constexpr uint32_t kDuration       = 15000;
    constexpr uint8_t  kChannel        = 15;

    MockPlatform platform;

    ON_CALL(platform, ReceiveAt)
        .WillByDefault([&platform](uint8_t aChannel, otRadioTime32 aStart, uint32_t aDuration) -> otError {
            return platform.FakePlatform::ReceiveAt(aChannel, aStart, aDuration);
        });

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetRxOnWhenIdle(false), kErrorNone);

    platform.GoInUs(kBeforeRollover);
    ASSERT_EQ(platform.GetNow(), kBeforeRollover);

    EXPECT_CALL(platform, ReceiveAt(kChannel, static_cast<otRadioTime32>(kAfterRollover), kDuration)).Times(1);

    ASSERT_EQ(platform.mRadioSpinel.ReceiveAt(kAfterRollover, kDuration, kChannel), kErrorNone);
    EXPECT_EQ(platform.GetReceiveChannel(), 0);

    platform.GoInUs(kAfterRollover - kBeforeRollover);
    EXPECT_EQ(platform.GetReceiveChannel(), 0);

    platform.GoInUs(1);
    EXPECT_EQ(platform.GetReceiveChannel(), kChannel);

    platform.GoInUs(kDuration - 1);
    EXPECT_EQ(platform.GetReceiveChannel(), kChannel);

    platform.GoInUs(1);
    EXPECT_EQ(platform.GetReceiveChannel(), 0);

    // Also verify an already-started window whose start is just before 32-bit rollover while `now` is past rollover.
    {
        constexpr uint64_t kPastRolloverWhen = 0xfffff000ULL;
        constexpr uint64_t kNowPastRollover  = 0x100008000ULL;
        constexpr uint32_t kSpanningDuration = 50000;
        constexpr uint8_t  kSpanningChannel  = 20;

        platform.GoInUs(kNowPastRollover - platform.GetNow());
        ASSERT_EQ(platform.GetNow(), kNowPastRollover);

        EXPECT_CALL(platform,
                    ReceiveAt(kSpanningChannel, static_cast<otRadioTime32>(kPastRolloverWhen), kSpanningDuration))
            .Times(1);

        ASSERT_EQ(platform.mRadioSpinel.ReceiveAt(kPastRolloverWhen, kSpanningDuration, kSpanningChannel), kErrorNone);
        EXPECT_EQ(platform.GetReceiveChannel(), kSpanningChannel);

        platform.GoInUs((kPastRolloverWhen + kSpanningDuration) - kNowPastRollover);
        EXPECT_EQ(platform.GetReceiveChannel(), kSpanningChannel);

        platform.GoInUs(1);
        EXPECT_EQ(platform.GetReceiveChannel(), 0);
    }
}

TEST(RadioSpinelReceiveAt, shouldHandleOngoingReceiveWindow)
{
    class MockPlatform : public FakeCoprocessorPlatform
    {
    public:
        MOCK_METHOD(otError, ReceiveAt, (uint8_t aChannel, otRadioTime32 aStart, uint32_t aDuration), (override));
    };

    MockPlatform platform;

    ON_CALL(platform, ReceiveAt)
        .WillByDefault([&platform](uint8_t aChannel, otRadioTime32 aStart, uint32_t aDuration) -> otError {
            return platform.FakePlatform::ReceiveAt(aChannel, aStart, aDuration);
        });

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetRxOnWhenIdle(false), kErrorNone);

    // 1. Schedule a window whose start time is slightly in the past (`when < now < when + duration`).
    platform.GoInUs(100000);
    ASSERT_EQ(platform.GetNow(), 100000ULL);

    EXPECT_CALL(platform, ReceiveAt(12, static_cast<otRadioTime32>(96000), 10000)).Times(1);
    ASSERT_EQ(platform.mRadioSpinel.ReceiveAt(96000, 10000, 12), kErrorNone);
    EXPECT_EQ(platform.GetReceiveChannel(), 12);

    platform.GoInUs(6000);
    EXPECT_EQ(platform.GetReceiveChannel(), 12);

    platform.GoInUs(1);
    EXPECT_EQ(platform.GetReceiveChannel(), 0);

    // 2. Shrink and switch channel of an already-active window.
    EXPECT_CALL(platform, ReceiveAt(11, static_cast<otRadioTime32>(200000), 50000)).Times(1);
    ASSERT_EQ(platform.mRadioSpinel.ReceiveAt(200000, 50000, 11), kErrorNone);

    platform.GoInUs(210000 - platform.GetNow());
    ASSERT_EQ(platform.GetNow(), 210000ULL);
    EXPECT_EQ(platform.GetReceiveChannel(), 11);

    EXPECT_CALL(platform, ReceiveAt(15, static_cast<otRadioTime32>(205000), 15000)).Times(1);
    ASSERT_EQ(platform.mRadioSpinel.ReceiveAt(205000, 15000, 15), kErrorNone);
    EXPECT_EQ(platform.GetReceiveChannel(), 15);

    platform.GoInUs(10000);
    EXPECT_EQ(platform.GetReceiveChannel(), 15);

    platform.GoInUs(1);
    EXPECT_EQ(platform.GetReceiveChannel(), 0);
}

TEST(RadioSpinelReceiveAt, shouldRejectInvalidArgs)
{
    class MockPlatform : public FakeCoprocessorPlatform
    {
    public:
        MOCK_METHOD(otError, ReceiveAt, (uint8_t aChannel, otRadioTime32 aStart, uint32_t aDuration), (override));
    };

    constexpr uint64_t kMaxTimeOffset = 0x7fffffffULL;
    constexpr uint64_t kNow           = 100000;

    MockPlatform platform;

    ON_CALL(platform, ReceiveAt)
        .WillByDefault([&platform](uint8_t aChannel, otRadioTime32 aStart, uint32_t aDuration) -> otError {
            return platform.FakePlatform::ReceiveAt(aChannel, aStart, aDuration);
        });

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetRxOnWhenIdle(false), kErrorNone);

    platform.GoInUs(kNow);
    ASSERT_EQ(platform.GetNow(), kNow);

    EXPECT_CALL(platform, ReceiveAt).Times(0);

    // Zero duration is rejected.
    EXPECT_EQ(platform.mRadioSpinel.ReceiveAt(kNow + 10000, 0, 11), kErrorInvalidArgs);
    EXPECT_EQ(platform.mRadioSpinel.ReceiveAt(kNow, 0, 11), kErrorInvalidArgs);

    // Expired window (`when + duration <= now`) is rejected.
    EXPECT_EQ(platform.mRadioSpinel.ReceiveAt(kNow - 10000, 10000, 11), kErrorInvalidArgs);
    EXPECT_EQ(platform.mRadioSpinel.ReceiveAt(kNow - 20000, 10000, 11), kErrorInvalidArgs);

    // Future `when` exceeding the 32-bit half-range (`when - now > 0x7fffffff`) is rejected.
    EXPECT_EQ(platform.mRadioSpinel.ReceiveAt(kNow + kMaxTimeOffset + 1, 10000, 11), kErrorInvalidArgs);
    EXPECT_EQ(platform.mRadioSpinel.ReceiveAt(kNow + 0x100000000ULL, 10000, 11), kErrorInvalidArgs);

    // Past `when` exceeding the 32-bit half-range (`now - when > 0x7fffffff`) is rejected even with large duration.
    platform.GoInUs(kMaxTimeOffset + 1);
    EXPECT_EQ(platform.mRadioSpinel.ReceiveAt(kNow, 0x90000000U, 11), kErrorInvalidArgs);

    // Exact maximum valid future offset (`when - now == 0x7fffffff`) is accepted.
    {
        uint64_t maxValidWhen = platform.GetNow() + kMaxTimeOffset;

        EXPECT_CALL(platform, ReceiveAt(11, static_cast<otRadioTime32>(maxValidWhen), 10000)).Times(1);
        EXPECT_EQ(platform.mRadioSpinel.ReceiveAt(maxValidWhen, 10000, 11), kErrorNone);
    }
}

TEST(RadioSpinelTransmit, shouldSkipCsmaBackoffWhenCsmaCaIsEnabledAndMaxBackoffsIsZero)
{
    class MockPlatform : public FakeCoprocessorPlatform
    {
    public:
        MOCK_METHOD(otError, Transmit, (otRadioFrame * aFrame), (override));
        MOCK_METHOD(otError, Receive, (uint8_t aChannel), (override));
    };

    MockPlatform platform;

    constexpr Mac::PanId kSrcPanId  = 0x1234;
    constexpr Mac::PanId kDstPanId  = 0x4321;
    constexpr uint8_t    kDstAddr[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    constexpr uint16_t   kSrcAddr   = 0xac00;
    constexpr int8_t     kTxPower   = 100;

    uint8_t      frameBuffer[OT_RADIO_FRAME_MAX_SIZE];
    Mac::TxFrame txFrame{};

    txFrame.mPsdu = frameBuffer;

    {
        Mac::TxFrame::BuildInfo buildInfo;

        buildInfo.mType    = Mac::Frame::kTypeData;
        buildInfo.mVersion = Mac::Frame::kVersion2006;
        buildInfo.mAddrs.mSource.SetShort(kSrcAddr);
        buildInfo.mAddrs.mDestination.SetExtended(kDstAddr);
        buildInfo.mPanIds.SetSource(kSrcPanId);
        buildInfo.mPanIds.SetDestination(kDstPanId);
        buildInfo.mSecurityLevel = Mac::Frame::kSecurityEncMic32;

        txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    }

    txFrame.mInfo.mTxInfo.mCsmaCaEnabled   = true;
    txFrame.mInfo.mTxInfo.mMaxCsmaBackoffs = 0;
    txFrame.mChannel                       = 11;

    EXPECT_CALL(platform, Transmit(Truly([](otRadioFrame *aFrame) -> bool {
                    Mac::Frame &frame = *static_cast<Mac::Frame *>(aFrame);
                    return frame.mInfo.mTxInfo.mCsmaCaEnabled == true && frame.mInfo.mTxInfo.mMaxCsmaBackoffs == 0;
                })))
        .Times(1);

    EXPECT_CALL(platform, Receive).Times(AnyNumber());
    // Receive(11) will be called exactly once to prepare for TX because the fake platform doesn't support sleep-to-tx
    // capability.
    EXPECT_CALL(platform, Receive(11)).Times(1);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Transmit(txFrame), kErrorNone);

    platform.GoInMs(1000);
}

TEST(RadioSpinelSrcMatch, shouldBeAbleToEnableRadioSrcMatch)
{
    FakeCoprocessorPlatform platform;

    platform.SrcMatchEnable(false);
    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnableSrcMatch(true), kErrorNone);
    ASSERT_EQ(platform.SrcMatchIsEnabled(), true);
}

TEST(RadioSpinelSrcMatch, shouldBeAbleToDisableRadioSrcMatch)
{
    FakeCoprocessorPlatform platform;

    platform.SrcMatchEnable(true);
    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnableSrcMatch(false), kErrorNone);
    ASSERT_EQ(platform.SrcMatchIsEnabled(), false);
}

TEST(RadioSpinelSrcMatch, shouldBeAbleToAddRadioSrcMatchShortEntry)
{
    constexpr uint16_t      kTestShortAddr = 0x1234;
    FakeCoprocessorPlatform platform;

    platform.SrcMatchEnable(true);

    ASSERT_EQ(platform.SrcMatchHasShortEntry(kTestShortAddr), 0);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.AddSrcMatchShortEntry(kTestShortAddr), kErrorNone);

    ASSERT_EQ(platform.SrcMatchHasShortEntry(kTestShortAddr), 1);
}

TEST(RadioSpinelSrcMatch, shouldBeAbleToClearRadioSrcMatchShortEntry)
{
    constexpr uint16_t      kTestShortAddr = 0x1234;
    FakeCoprocessorPlatform platform;

    platform.SrcMatchEnable(true);
    platform.SrcMatchAddShortEntry(kTestShortAddr);

    ASSERT_EQ(platform.SrcMatchHasShortEntry(kTestShortAddr), 1);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.ClearSrcMatchShortEntry(kTestShortAddr), kErrorNone);

    ASSERT_EQ(platform.SrcMatchHasShortEntry(kTestShortAddr), 0);
}

TEST(RadioSpinelSrcMatch, shouldBeAbleToAddRadioSrcMatchExtEntry)
{
    constexpr otExtAddress  kTestExtAddr{0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    constexpr otExtAddress  kTestExtAddrReversed{0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
    FakeCoprocessorPlatform platform;

    platform.SrcMatchEnable(true);
    platform.SrcMatchClearExtEntries();

    ASSERT_EQ(platform.SrcMatchHasExtEntry(kTestExtAddr), 0);
    ASSERT_EQ(platform.SrcMatchHasExtEntry(kTestExtAddrReversed), 0);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.AddSrcMatchExtEntry(kTestExtAddr), kErrorNone);

    ASSERT_EQ(platform.SrcMatchHasExtEntry(kTestExtAddr), 0);
    ASSERT_EQ(platform.SrcMatchHasExtEntry(kTestExtAddrReversed), 1);
}

TEST(RadioSpinelSrcMatch, shouldBeAbleToClearRadioSrcMatchExtEntry)
{
    constexpr otExtAddress  kTestExtAddr{0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    constexpr otExtAddress  kTestExtAddrReversed{0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
    FakeCoprocessorPlatform platform;

    platform.SrcMatchEnable(true);
    platform.SrcMatchAddExtEntry(kTestExtAddrReversed);

    ASSERT_EQ(platform.SrcMatchHasExtEntry(kTestExtAddrReversed), 1);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.ClearSrcMatchExtEntry(kTestExtAddr), kErrorNone);

    ASSERT_EQ(platform.SrcMatchHasExtEntry(kTestExtAddrReversed), 0);
}

TEST(RadioSpinelSrcMatch, shouldBeAbleToClearAllRadioSrcMatchShortEntres)
{
    constexpr uint16_t      kTestShortAddr = 0x1234;
    FakeCoprocessorPlatform platform;

    platform.SrcMatchEnable(true);
    platform.SrcMatchAddShortEntry(kTestShortAddr);

    ASSERT_EQ(platform.SrcMatchHasShortEntry(kTestShortAddr), 1);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.ClearSrcMatchShortEntries(), kErrorNone);

    ASSERT_EQ(platform.SrcMatchCountShortEntries(), 0);
}

TEST(RadioSpinelSrcMatch, shouldBeAbleToClearAllRadioSrcMatchExtEntres)
{
    constexpr otExtAddress  kTestExtAddrReversed{0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
    FakeCoprocessorPlatform platform;

    platform.SrcMatchEnable(true);
    platform.SrcMatchAddExtEntry(kTestExtAddrReversed);

    ASSERT_EQ(platform.SrcMatchHasExtEntry(kTestExtAddrReversed), 1);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.ClearSrcMatchExtEntries(), kErrorNone);

    ASSERT_EQ(platform.SrcMatchCountExtEntries(), 0);
}

#if OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0
TEST(RadioSpinelMaxPowerTable, shouldRestoreEachChannelWithItsOwnPower)
{
    constexpr uint8_t kChannelA = 11;
    constexpr uint8_t kChannelB = 15;
    constexpr uint8_t kChannelC = 26;
    constexpr int16_t kPowerA   = 500;
    constexpr int16_t kPowerB   = 1400;
    constexpr int16_t kPowerC   = 2000;

    FakeCoprocessorPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    ASSERT_EQ(platform.mRadioSpinel.SetChannelMaxTransmitPower(kChannelA, kPowerA), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetChannelMaxTransmitPower(kChannelB, kPowerB), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetChannelMaxTransmitPower(kChannelC, kPowerC), kErrorNone);

#if OPENTHREAD_CONFIG_POWER_CALIBRATION_ENABLE && OPENTHREAD_CONFIG_PLATFORM_POWER_CALIBRATION_ENABLE
    {
        const uint8_t kRawPowerSetting[] = {0x01};
        int16_t       targetPower        = 0;
        int16_t       actualPower        = 0;
        uint8_t       rawPowerSetting[sizeof(kRawPowerSetting)];
        uint16_t      rawPowerSettingLength;

        for (uint8_t channel = Radio::kChannelMin; channel <= Radio::kChannelMax; channel++)
        {
            ASSERT_EQ(platform.mRadioSpinel.AddCalibratedPower(channel, 0, kRawPowerSetting, sizeof(kRawPowerSetting)),
                      kErrorNone);
        }

        // Forget what the RCP was told, so what follows can only come from the
        // restore itself.
        ASSERT_EQ(
            otPlatRadioSetChannelTargetPower(FakePlatform::CurrentInstance(), kChannelA, OT_RADIO_POWER_INVALID_IN_MBM),
            kErrorNone);
        ASSERT_EQ(
            otPlatRadioSetChannelTargetPower(FakePlatform::CurrentInstance(), kChannelB, OT_RADIO_POWER_INVALID_IN_MBM),
            kErrorNone);
        ASSERT_EQ(
            otPlatRadioSetChannelTargetPower(FakePlatform::CurrentInstance(), kChannelC, OT_RADIO_POWER_INVALID_IN_MBM),
            kErrorNone);

        platform.mRadioSpinel.RestoreProperties();

        rawPowerSettingLength = sizeof(rawPowerSetting);
        ASSERT_EQ(otPlatDiagRadioGetPowerSettings(FakePlatform::CurrentInstance(), kChannelA, &targetPower,
                                                  &actualPower, rawPowerSetting, &rawPowerSettingLength),
                  kErrorNone);
        EXPECT_EQ(targetPower, kPowerA);

        rawPowerSettingLength = sizeof(rawPowerSetting);
        ASSERT_EQ(otPlatDiagRadioGetPowerSettings(FakePlatform::CurrentInstance(), kChannelB, &targetPower,
                                                  &actualPower, rawPowerSetting, &rawPowerSettingLength),
                  kErrorNone);
        EXPECT_EQ(targetPower, kPowerB);

        rawPowerSettingLength = sizeof(rawPowerSetting);
        ASSERT_EQ(otPlatDiagRadioGetPowerSettings(FakePlatform::CurrentInstance(), kChannelC, &targetPower,
                                                  &actualPower, rawPowerSetting, &rawPowerSettingLength),
                  kErrorNone);
        EXPECT_EQ(targetPower, kPowerC);

        rawPowerSettingLength = sizeof(rawPowerSetting);
        ASSERT_EQ(otPlatDiagRadioGetPowerSettings(FakePlatform::CurrentInstance(), 12, &targetPower, &actualPower,
                                                  rawPowerSetting, &rawPowerSettingLength),
                  kErrorNone);
        constexpr int16_t kDefaultPower = MaxPowerTable::kPowerDefault;
        EXPECT_EQ(targetPower, kDefaultPower);
    }
#else
    ASSERT_EQ(platform.ChannelTargetPowerGet(kChannelA), kPowerA);
    ASSERT_EQ(platform.ChannelTargetPowerGet(kChannelB), kPowerB);
    ASSERT_EQ(platform.ChannelTargetPowerGet(kChannelC), kPowerC);

    // Forget what the RCP was told, so what follows can only come from the
    // restore itself.
    platform.ChannelTargetPowerClear();
    ASSERT_EQ(platform.ChannelTargetPowerCount(), 0u);

    platform.mRadioSpinel.RestoreProperties();

    // Each configured channel comes back with its own power, not with a
    // neighbour's and not with the table default.
    EXPECT_EQ(platform.ChannelTargetPowerGet(kChannelA), kPowerA);
    EXPECT_EQ(platform.ChannelTargetPowerGet(kChannelB), kPowerB);
    EXPECT_EQ(platform.ChannelTargetPowerGet(kChannelC), kPowerC);

    // Channels never configured keep the table default, which is what the
    // restore sends for them. Copied into a local first: `kPowerDefault` is a
    // `static constexpr` with no out-of-line definition, and EXPECT_EQ binds
    // its arguments by reference, which would odr-use it.
    constexpr int16_t kDefaultPower = MaxPowerTable::kPowerDefault;
    EXPECT_EQ(platform.ChannelTargetPowerGet(12), kDefaultPower);
#endif
}

TEST(RadioSpinelMaxPowerTable, shouldNotTouchTheRcpWhenNoChannelWasConfigured)
{
    FakeCoprocessorPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    platform.ChannelMaxTxPowerClear();
    platform.ChannelTargetPowerClear();
    platform.mRadioSpinel.RestoreProperties();

    // Nothing was configured, so the restore must not send the table's
    // defaults to the RCP -- 16 blocking transactions on every recovery for a
    // feature nobody asked for.
    EXPECT_EQ(platform.ChannelMaxTxPowerCount(), 0u);
    EXPECT_EQ(platform.ChannelTargetPowerCount(), 0u);
}

#if !(OPENTHREAD_CONFIG_POWER_CALIBRATION_ENABLE && OPENTHREAD_CONFIG_PLATFORM_POWER_CALIBRATION_ENABLE)
TEST(RadioSpinelMaxPowerTable, shouldSurviveAnRcpThatDoesNotImplementIt)
{
    constexpr uint8_t kChannel = 11;
    constexpr int16_t kPower   = 500;

    FakeCoprocessorPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetChannelMaxTransmitPower(kChannel, kPower), kErrorNone);

    // From here the RCP refuses the property. A firmware that lacks it answers
    // `SPINEL_STATUS_PROP_NOT_FOUND` while this returns
    // `SPINEL_STATUS_UNIMPLEMENTED`, but both reach the host as
    // `OT_ERROR_NOT_IMPLEMENTED`, which is the path under test.
    platform.ChannelMaxTxPowerFailWith(OT_ERROR_NOT_IMPLEMENTED);
    platform.ChannelTargetPowerFailWith(OT_ERROR_NOT_IMPLEMENTED);
    platform.ChannelMaxTxPowerClear();
    platform.ChannelTargetPowerClear();

    // Must not abort: this used to be a `DieNow()`, so a regression takes the
    // whole test binary down rather than failing an assertion.
    platform.mRadioSpinel.RestoreProperties();

    EXPECT_EQ(platform.ChannelMaxTxPowerCount(), 0u);
    EXPECT_EQ(platform.ChannelTargetPowerCount(), 0u);

    // And it must give up rather than ask again on every later recovery, even
    // once the RCP would accept it.
    platform.ChannelMaxTxPowerFailWith(OT_ERROR_NONE);
    platform.ChannelTargetPowerFailWith(OT_ERROR_NONE);
    platform.mRadioSpinel.RestoreProperties();

    EXPECT_EQ(platform.ChannelMaxTxPowerCount(), 0u);
    EXPECT_EQ(platform.ChannelTargetPowerCount(), 0u);
}

TEST(RadioSpinelMaxPowerTable, shouldFallbackToLegacyMaxPowerWhenTargetPowerNotSupported)
{
    constexpr uint8_t kChannel     = 11;
    constexpr uint8_t kNegChannel  = 12;
    constexpr int16_t kPower       = 1234;
    constexpr int16_t kNegPowerMbm = -550;

    FakeCoprocessorPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    platform.ChannelTargetPowerFailWith(OT_ERROR_NOT_IMPLEMENTED);

    ASSERT_EQ(platform.mRadioSpinel.SetChannelMaxTransmitPower(kChannel, kPower), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetChannelMaxTransmitPower(kNegChannel, kNegPowerMbm), kErrorNone);

    // Fallback sends SPINEL_PROP_PHY_CHAN_MAX_POWER in 1 dBm (1234 -> 12, -550 -> -6).
    EXPECT_EQ(platform.ChannelMaxTxPowerGet(kChannel), 12);
    EXPECT_EQ(platform.ChannelMaxTxPowerGet(kNegChannel), -6);
    EXPECT_EQ(platform.ChannelTargetPowerCount(), 0u);

    // Restore should also use legacy max power table.
    platform.ChannelMaxTxPowerClear();
    platform.mRadioSpinel.RestoreProperties();

    EXPECT_EQ(platform.ChannelMaxTxPowerGet(kChannel), 12);
    EXPECT_EQ(platform.ChannelMaxTxPowerGet(kNegChannel), -6);
}
#endif

TEST(RadioSpinelSrcMatch, shouldNotDuplicateSrcMatchEntriesOnRestoreProperties)
{
    constexpr uint16_t      kTestShortAddr = 0x1234;
    constexpr otExtAddress  kTestExtAddr{0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    constexpr otExtAddress  kTestExtAddrReversed{0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
    FakeCoprocessorPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    ASSERT_EQ(platform.mRadioSpinel.AddSrcMatchShortEntry(kTestShortAddr), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.AddSrcMatchExtEntry(kTestExtAddr), kErrorNone);

    ASSERT_EQ(platform.SrcMatchCountShortEntries(), 1);
    ASSERT_EQ(platform.SrcMatchCountExtEntries(), 1);
    ASSERT_EQ(platform.SrcMatchHasShortEntry(kTestShortAddr), 1);
    ASSERT_EQ(platform.SrcMatchHasExtEntry(kTestExtAddrReversed), 1);

    // Simulate RCP recovery by calling RestoreProperties multiple times.
    // Without clearing entries first, this would create duplicates.
    platform.mRadioSpinel.RestoreProperties();
    platform.mRadioSpinel.RestoreProperties();

    ASSERT_EQ(platform.SrcMatchCountShortEntries(), 1);
    ASSERT_EQ(platform.SrcMatchCountExtEntries(), 1);
    ASSERT_EQ(platform.SrcMatchHasShortEntry(kTestShortAddr), 1);
    ASSERT_EQ(platform.SrcMatchHasExtEntry(kTestExtAddrReversed), 1);
}
#endif // OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0

TEST(RadioSpinelProperty, shouldSetEmptyPropertyValue)
{
    constexpr uint16_t      kTestShortAddr = 0x1234;
    const uint8_t          *empty          = nullptr;
    FakeCoprocessorPlatform platform;

    platform.SrcMatchEnable(true);
    platform.SrcMatchAddShortEntry(kTestShortAddr);
    ASSERT_EQ(platform.SrcMatchCountShortEntries(), 1);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.Set(SPINEL_PROP_MAC_SRC_MATCH_SHORT_ADDRESSES, SPINEL_DATATYPE_DATA_S, empty, 0),
              kErrorNone);
    EXPECT_EQ(platform.SrcMatchCountShortEntries(), 0);
}

TEST(RadioSpinelTargetPower, shouldSetChannelTargetPowerAndRejectInvalidChannel)
{
    constexpr uint8_t kChannelA        = 11;
    constexpr uint8_t kChannelB        = 18;
    constexpr uint8_t kChannelDisabled = 26;
    constexpr int16_t kPowerA          = 1234;
    constexpr int16_t kPowerB          = -550;
    constexpr int16_t kPowerDisabled   = INT16_MAX;

    FakeCoprocessorPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    EXPECT_EQ(platform.mRadioSpinel.SetChannelTargetPower(10, kPowerA), kErrorInvalidArgs);
    EXPECT_EQ(platform.mRadioSpinel.SetChannelTargetPower(27, kPowerA), kErrorInvalidArgs);
#if !(OPENTHREAD_CONFIG_POWER_CALIBRATION_ENABLE && OPENTHREAD_CONFIG_PLATFORM_POWER_CALIBRATION_ENABLE)
    EXPECT_EQ(platform.ChannelTargetPowerCount(), 0u);
#endif

    ASSERT_EQ(platform.mRadioSpinel.SetChannelTargetPower(kChannelA, kPowerA), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetChannelTargetPower(kChannelB, kPowerB), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetChannelTargetPower(kChannelDisabled, kPowerDisabled), kErrorNone);

#if OPENTHREAD_CONFIG_POWER_CALIBRATION_ENABLE && OPENTHREAD_CONFIG_PLATFORM_POWER_CALIBRATION_ENABLE
    {
        const uint8_t kRawPowerSetting[] = {0x01};
        int16_t       targetPower        = 0;
        int16_t       actualPower        = 0;
        uint8_t       rawPowerSetting[sizeof(kRawPowerSetting)];
        uint16_t      rawPowerSettingLength;

        ASSERT_EQ(platform.mRadioSpinel.AddCalibratedPower(kChannelA, 0, kRawPowerSetting, sizeof(kRawPowerSetting)),
                  kErrorNone);
        ASSERT_EQ(platform.mRadioSpinel.AddCalibratedPower(kChannelB, 0, kRawPowerSetting, sizeof(kRawPowerSetting)),
                  kErrorNone);
        ASSERT_EQ(
            platform.mRadioSpinel.AddCalibratedPower(kChannelDisabled, 0, kRawPowerSetting, sizeof(kRawPowerSetting)),
            kErrorNone);

        rawPowerSettingLength = sizeof(rawPowerSetting);
        ASSERT_EQ(otPlatDiagRadioGetPowerSettings(FakePlatform::CurrentInstance(), kChannelA, &targetPower,
                                                  &actualPower, rawPowerSetting, &rawPowerSettingLength),
                  kErrorNone);
        EXPECT_EQ(targetPower, kPowerA);

        rawPowerSettingLength = sizeof(rawPowerSetting);
        ASSERT_EQ(otPlatDiagRadioGetPowerSettings(FakePlatform::CurrentInstance(), kChannelB, &targetPower,
                                                  &actualPower, rawPowerSetting, &rawPowerSettingLength),
                  kErrorNone);
        EXPECT_EQ(targetPower, kPowerB);

        // `kPowerDisabled` (`INT16_MAX`) disables the channel, so no power settings are available.
        rawPowerSettingLength = sizeof(rawPowerSetting);
        EXPECT_EQ(otPlatDiagRadioGetPowerSettings(FakePlatform::CurrentInstance(), kChannelDisabled, &targetPower,
                                                  &actualPower, rawPowerSetting, &rawPowerSettingLength),
                  kErrorNotFound);
    }
#else
    EXPECT_EQ(platform.ChannelTargetPowerGet(kChannelA), kPowerA);
    EXPECT_EQ(platform.ChannelTargetPowerGet(kChannelB), kPowerB);
    EXPECT_EQ(platform.ChannelTargetPowerGet(kChannelDisabled), kPowerDisabled);
    EXPECT_EQ(platform.ChannelTargetPowerGet(12), FakePlatform::kNoTargetPower);

    platform.ChannelTargetPowerFailWith(OT_ERROR_NOT_IMPLEMENTED);
    EXPECT_EQ(platform.mRadioSpinel.SetChannelTargetPower(kChannelA, kPowerA), kErrorNotImplemented);
#endif
}

TEST(RadioSpinelProperty, shouldGetEmptyPropertyValue)
{
    FakeCoprocessorPlatform platform;
    uint8_t                 buffer[32];
    spinel_size_t           length = sizeof(buffer);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    ASSERT_EQ(platform.mRadioSpinel.Get(SPINEL_PROP_MAC_SCAN_MASK, SPINEL_DATATYPE_DATA_S, buffer, &length),
              kErrorNone);
    ASSERT_GT(length, 0u);

    ASSERT_EQ(platform.mRadioSpinel.Set(SPINEL_PROP_MAC_SCAN_MASK, SPINEL_DATATYPE_DATA_S, nullptr, 0), kErrorNone);

    length = sizeof(buffer);
    EXPECT_EQ(platform.mRadioSpinel.Get(SPINEL_PROP_MAC_SCAN_MASK, SPINEL_DATATYPE_DATA_S, buffer, &length),
              kErrorNone);
    EXPECT_EQ(length, 0u);
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mSpinelParseErrorCount, 0u);
}

TEST(RadioSpinelRadioAvailability, shouldSendRadioAvailabilityPropertyWhenUpdated)
{
    struct FrameCapture
    {
        bool                 mReceived       = false;
        spinel_status_t      mLastStatus     = SPINEL_STATUS_OK;
        uint64_t             mStartTime      = 0;
        uint8_t              mSlotDuration   = 0;
        uint8_t              mNumSlots       = 0;
        std::vector<uint8_t> mAvailableSlots = {};
        std::vector<uint8_t> mPreferredSlots = {};
    };

    FakeCoprocessorPlatform platform;
    FrameCapture            capture;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    platform.mSpinelDriver.SetFrameHandler(
        [](const uint8_t *aFrame, uint16_t aLength, uint8_t aHeader, bool &aSave, void *aContext) {
            OT_UNUSED_VARIABLE(aHeader);

            FrameCapture     *ctx          = static_cast<FrameCapture *>(aContext);
            uint8_t           header       = 0;
            unsigned int      cmd          = 0;
            spinel_prop_key_t key          = 0;
            const uint8_t    *valuePtr     = nullptr;
            spinel_size_t     valueLen     = 0;
            const uint8_t    *availPtr     = nullptr;
            spinel_size_t     availLen     = 0;
            const uint8_t    *preferredPtr = nullptr;
            spinel_size_t     preferredLen = 0;

            aSave = false;

            ASSERT_GT(spinel_datatype_unpack(aFrame, aLength, "CiiD", &header, &cmd, &key, &valuePtr, &valueLen), 0);

            if ((cmd == SPINEL_CMD_PROP_VALUE_IS) && (key == SPINEL_PROP_LAST_STATUS))
            {
                ASSERT_GT(spinel_datatype_unpack(valuePtr, valueLen, "i", &ctx->mLastStatus), 0);
            }

            if ((cmd == SPINEL_CMD_PROP_VALUE_IS) && (key == SPINEL_PROP_RCP_RADIO_AVAILABILITY))
            {
                ctx->mReceived = true;
                ASSERT_GT(spinel_datatype_unpack(valuePtr, valueLen, "XCCdD", &ctx->mStartTime, &ctx->mSlotDuration,
                                                 &ctx->mNumSlots, &availPtr, &availLen, &preferredPtr, &preferredLen),
                          0);
                ctx->mAvailableSlots.assign(availPtr, availPtr + availLen);

                if (preferredLen > 0)
                {
                    const uint8_t *prefDataPtr = nullptr;
                    spinel_size_t  prefDataLen = 0;

                    ASSERT_GT(spinel_datatype_unpack(preferredPtr, preferredLen, "d", &prefDataPtr, &prefDataLen), 0);
                    ctx->mPreferredSlots.assign(prefDataPtr, prefDataPtr + prefDataLen);
                }
                else
                {
                    ctx->mPreferredSlots.clear();
                }
            }
        },
        nullptr, &capture);

    // 1. Update with both available slots and preferred slots (12 slots -> 2 bytes)
    {
        const uint8_t kAvailSlots[]     = {0xa5, 0xf0};
        const uint8_t kPreferredSlots[] = {0x05, 0x30};

        capture = FrameCapture{};
        platform.UpdateRadioAvailability(123456789ULL, OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US, kAvailSlots,
                                         kPreferredSlots, 12);
        platform.GoInMs(1);

        EXPECT_TRUE(capture.mReceived);
        EXPECT_EQ(capture.mStartTime, 123456789ULL);
        EXPECT_EQ(capture.mSlotDuration, OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US);
        EXPECT_EQ(capture.mNumSlots, 12);
        EXPECT_EQ(capture.mAvailableSlots, std::vector<uint8_t>({0xa5, 0xf0}));
        EXPECT_EQ(capture.mPreferredSlots, std::vector<uint8_t>({0x05, 0x30}));
    }

    // 2. Update without preferred slots (nullptr) (8 slots -> 1 byte)
    {
        const uint8_t kAvailSlots[] = {0x5a};

        capture = FrameCapture{};
        platform.UpdateRadioAvailability(987654321ULL, OT_RADIO_AVAILABILITY_SLOT_DURATION_1250_US, kAvailSlots,
                                         nullptr, 8);
        platform.GoInMs(1);

        EXPECT_TRUE(capture.mReceived);
        EXPECT_EQ(capture.mStartTime, 987654321ULL);
        EXPECT_EQ(capture.mSlotDuration, OT_RADIO_AVAILABILITY_SLOT_DURATION_1250_US);
        EXPECT_EQ(capture.mNumSlots, 8);
        EXPECT_EQ(capture.mAvailableSlots, std::vector<uint8_t>({0x5a}));
        EXPECT_TRUE(capture.mPreferredSlots.empty());
    }

    // 3. Update with 0 slots (radio always available)
    {
        const uint8_t kPreferredSlots[] = {0x05};

        capture = FrameCapture{};
        platform.UpdateRadioAvailability(555666777ULL, OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US, nullptr,
                                         kPreferredSlots, 0);
        platform.GoInMs(1);

        EXPECT_TRUE(capture.mReceived);
        EXPECT_EQ(capture.mStartTime, 555666777ULL);
        EXPECT_EQ(capture.mNumSlots, 0);
        EXPECT_TRUE(capture.mAvailableSlots.empty());
        EXPECT_TRUE(capture.mPreferredSlots.empty());
    }

    // 4. Multiple updates before the tasklet runs are coalesced and the latest schedule is sent.
    {
        const uint8_t kOldAvailSlots[] = {0x11};
        const uint8_t kNewAvailSlots[] = {0x22};

        capture = FrameCapture{};
        platform.UpdateRadioAvailability(1000ULL, OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US, kOldAvailSlots, nullptr,
                                         8);
        platform.UpdateRadioAvailability(2000ULL, OT_RADIO_AVAILABILITY_SLOT_DURATION_1250_US, kNewAvailSlots, nullptr,
                                         8);
        platform.GoInMs(1);

        EXPECT_TRUE(capture.mReceived);
        EXPECT_EQ(capture.mStartTime, 2000ULL);
        EXPECT_EQ(capture.mSlotDuration, OT_RADIO_AVAILABILITY_SLOT_DURATION_1250_US);
        EXPECT_EQ(capture.mNumSlots, 8);
        EXPECT_EQ(capture.mAvailableSlots, std::vector<uint8_t>({0x22}));
        EXPECT_TRUE(capture.mPreferredSlots.empty());

        capture = FrameCapture{};
        platform.GoInMs(1);

        EXPECT_FALSE(capture.mReceived);
    }

    // 5. The preferred slots bitmap is omitted if it equals the available slots bitmap.
    {
        const uint8_t kSlots[] = {0x3c, 0xf0};

        capture = FrameCapture{};
        platform.UpdateRadioAvailability(3000ULL, OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US, kSlots, kSlots, 12);
        platform.GoInMs(1);

        EXPECT_TRUE(capture.mReceived);
        EXPECT_EQ(capture.mNumSlots, 12);
        EXPECT_EQ(capture.mAvailableSlots, std::vector<uint8_t>({0x3c, 0xf0}));
        EXPECT_TRUE(capture.mPreferredSlots.empty());
    }

    // 6. A schedule longer than `OT_RADIO_AVAILABILITY_MAX_DURATION_US` is reported as an error.
    {
        uint8_t availSlots[OT_RADIO_AVAILABILITY_MAX_BITMAP_SIZE];

        memset(availSlots, 0xff, sizeof(availSlots));

        // 97 slots of 625 us (60.625 ms), which would not fit into the bitmap arrays.
        capture = FrameCapture{};
        platform.UpdateRadioAvailability(4000ULL, OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US, availSlots, nullptr, 97);
        platform.GoInMs(1);

        EXPECT_FALSE(capture.mReceived);
        EXPECT_EQ(capture.mLastStatus, SPINEL_STATUS_INTERNAL_ERROR);

        // 49 slots of 1.25 ms (61.25 ms), which would fit into the bitmap arrays.
        capture = FrameCapture{};
        platform.UpdateRadioAvailability(5000ULL, OT_RADIO_AVAILABILITY_SLOT_DURATION_1250_US, availSlots, nullptr, 49);
        platform.GoInMs(1);

        EXPECT_FALSE(capture.mReceived);
        EXPECT_EQ(capture.mLastStatus, SPINEL_STATUS_INTERNAL_ERROR);

        // 96 slots of 625 us (60 ms) is the maximum.
        capture = FrameCapture{};
        platform.UpdateRadioAvailability(6000ULL, OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US, availSlots, nullptr, 96);
        platform.GoInMs(1);

        EXPECT_TRUE(capture.mReceived);
        EXPECT_EQ(capture.mNumSlots, 96);
        EXPECT_EQ(capture.mAvailableSlots.size(), static_cast<size_t>(OT_RADIO_AVAILABILITY_MAX_BITMAP_SIZE));
    }
}

TEST(RadioSpinelRadioAvailability, shouldGetRadioAvailabilityProperty)
{
    FakeCoprocessorPlatform platform;
    uint64_t                startTime    = 0;
    uint8_t                 slotDuration = 0;
    uint8_t                 numSlots     = 0;
    uint8_t                 availSlots[OT_RADIO_AVAILABILITY_MAX_BITMAP_SIZE];
    spinel_size_t           availLen = sizeof(availSlots);
    uint8_t                 preferredSlots[OT_RADIO_AVAILABILITY_MAX_BITMAP_SIZE];
    spinel_size_t           preferredLen = sizeof(preferredSlots);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    // 1. The radio driver has not reported radio availability.
    EXPECT_EQ(
        platform.mRadioSpinel.Get(SPINEL_PROP_RCP_RADIO_AVAILABILITY, SPINEL_DATATYPE_DATA_S, availSlots, &availLen),
        kErrorNotImplemented);
    availLen = sizeof(availSlots);

    // 2. The radio driver has reported radio availability. The unused bits in the last byte are cleared.
    {
        const uint8_t kAvailSlots[]     = {0xa5, 0x0f};
        const uint8_t kPreferredSlots[] = {0x05, 0x03};

        platform.UpdateRadioAvailability(123456789ULL, OT_RADIO_AVAILABILITY_SLOT_DURATION_1250_US, kAvailSlots,
                                         kPreferredSlots, 12);
        platform.GoInMs(1);

        ASSERT_EQ(platform.mRadioSpinel.Get(SPINEL_PROP_RCP_RADIO_AVAILABILITY,
                                            SPINEL_DATATYPE_UINT64_S SPINEL_DATATYPE_UINT8_S SPINEL_DATATYPE_UINT8_S
                                                SPINEL_DATATYPE_DATA_WLEN_S SPINEL_DATATYPE_DATA_WLEN_S,
                                            &startTime, &slotDuration, &numSlots, availSlots, &availLen, preferredSlots,
                                            &preferredLen),
                  kErrorNone);

        EXPECT_EQ(startTime, 123456789ULL);
        EXPECT_EQ(slotDuration, OT_RADIO_AVAILABILITY_SLOT_DURATION_1250_US);
        EXPECT_EQ(numSlots, 12);
        EXPECT_EQ(std::vector<uint8_t>(availSlots, availSlots + availLen), std::vector<uint8_t>({0xa5, 0x00}));
        EXPECT_EQ(std::vector<uint8_t>(preferredSlots, preferredSlots + preferredLen),
                  std::vector<uint8_t>({0x05, 0x00}));
    }
}

TEST(RadioSpinelRadioAvailability, shouldSendRadioAvailabilityPropertyAfterRadioStackReset)
{
    FakeCoprocessorPlatform platform;
    bool                    received = false;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    platform.mSpinelDriver.SetFrameHandler(
        [](const uint8_t *aFrame, uint16_t aLength, uint8_t aHeader, bool &aSave, void *aContext) {
            unsigned int      cmd = 0;
            spinel_prop_key_t key = 0;

            OT_UNUSED_VARIABLE(aHeader);
            aSave = false;

            if ((spinel_datatype_unpack(aFrame, aLength, "Cii", nullptr, &cmd, &key) > 0) &&
                (cmd == SPINEL_CMD_PROP_VALUE_IS) && (key == SPINEL_PROP_RCP_RADIO_AVAILABILITY))
            {
                *static_cast<bool *>(aContext) = true;
            }
        },
        nullptr, &received);

    // The radio availability callback is kept across `otInstanceResetRadioStack()`.
    otInstanceResetRadioStack(FakePlatform::CurrentInstance());

    {
        const uint8_t kAvailSlots[] = {0x5a};

        platform.UpdateRadioAvailability(1000ULL, OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US, kAvailSlots, nullptr, 8);
        platform.GoInMs(1);
    }

    EXPECT_TRUE(received);
}

namespace {

otError SendCommand(FakeCoprocessorPlatform &aPlatform,
                    uint32_t                 aCommand,
                    spinel_prop_key_t        aKey,
                    spinel_tid_t             aTid,
                    const char              *aFormat,
                    ...)
{
    va_list args;
    otError error;

    va_start(args, aFormat);
    error = aPlatform.mSpinelDriver.SendCommand(aCommand, aKey, aTid, aFormat, args);
    va_end(args);

    return error;
}

} // namespace

TEST(RadioSpinelTransmit, shouldRejectReceiveDuringPendingTransmit)
{
    class TxDonePlatform : public FakeCoprocessorPlatform
    {
    public:
        otError Transmit(otRadioFrame *aFrame) override
        {
            mTransmitCount++;
            otPlatRadioTxStarted(FakePlatform::CurrentInstance(), aFrame);
            otPlatRadioTxDone(FakePlatform::CurrentInstance(), aFrame, nullptr, OT_ERROR_NONE);
            return OT_ERROR_NONE;
        }

        uint32_t mTransmitCount = 0;
    };

    TxDonePlatform                                    platform;
    uint8_t                                           frameBuffer[OT_RADIO_FRAME_MAX_SIZE];
    Mac::TxFrame                                      txFrame{};
    std::map<spinel_tid_t, std::vector<unsigned int>> lastStatuses;

    constexpr spinel_tid_t kTxTid      = 13;
    constexpr spinel_tid_t kReceiveTid = 14;
    constexpr uint8_t      kChannel    = 11;

    txFrame.mPsdu = frameBuffer;

    {
        Mac::TxFrame::BuildInfo buildInfo;
        constexpr uint8_t       kDstAddr[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};

        buildInfo.mType    = Mac::Frame::kTypeData;
        buildInfo.mVersion = Mac::Frame::kVersion2006;
        buildInfo.mAddrs.mSource.SetShort(0xac00);
        buildInfo.mAddrs.mDestination.SetExtended(kDstAddr);
        buildInfo.mPanIds.SetSource(0x1234);
        buildInfo.mPanIds.SetDestination(0x4321);
        buildInfo.mSecurityLevel = Mac::Frame::kSecurityNone;

        txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    }

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    platform.mSpinelInterface.mFrameObserver = [&lastStatuses](const uint8_t *aFrame, uint16_t aLength) {
        uint8_t      header;
        unsigned int command;
        unsigned int key;
        unsigned int status;

        if ((spinel_datatype_unpack(aFrame, aLength,
                                    SPINEL_DATATYPE_UINT8_S SPINEL_DATATYPE_UINT_PACKED_S SPINEL_DATATYPE_UINT_PACKED_S
                                        SPINEL_DATATYPE_UINT_PACKED_S,
                                    &header, &command, &key, &status) > 0) &&
            (key == SPINEL_PROP_LAST_STATUS))
        {
            lastStatuses[SPINEL_HEADER_GET_TID(header)].push_back(status);
        }
    };

    // A frame waiting in `SubMac` for its target TX time, 5 ms from now.
    ASSERT_EQ(
        SendCommand(platform, SPINEL_CMD_PROP_VALUE_SET, SPINEL_PROP_STREAM_RAW, kTxTid,
                    SPINEL_DATATYPE_DATA_WLEN_S SPINEL_DATATYPE_UINT8_S SPINEL_DATATYPE_UINT8_S SPINEL_DATATYPE_UINT8_S
                        SPINEL_DATATYPE_BOOL_S SPINEL_DATATYPE_BOOL_S SPINEL_DATATYPE_BOOL_S SPINEL_DATATYPE_BOOL_S
                            SPINEL_DATATYPE_UINT32_S SPINEL_DATATYPE_UINT32_S,
                    txFrame.mPsdu, txFrame.mLength, kChannel, /* aMaxCsmaBackoffs */ 0,
                    /* aMaxFrameRetries */ 0, /* aCsmaCaEnabled */ false, /* aIsHeaderUpdated */ false,
                    /* aIsARetx */ false, /* aIsSecurityProcessed */ false, /* aTxDelay */ 5000,
                    static_cast<uint32_t>(platform.GetNow())),
        kErrorNone);
    platform.GoInUs(1000);
    EXPECT_EQ(platform.mTransmitCount, 0u);
    EXPECT_EQ(lastStatuses.count(kTxTid), 0u);

    // A receive request is rejected, and the frame is not dropped.
    ASSERT_EQ(SendCommand(platform, SPINEL_CMD_PROP_VALUE_SET, SPINEL_PROP_MAC_RAW_STREAM_ENABLED, kReceiveTid,
                          SPINEL_DATATYPE_BOOL_S, true),
              kErrorNone);
    platform.GoInUs(1);
    EXPECT_EQ(lastStatuses[kReceiveTid], std::vector<unsigned int>{SPINEL_STATUS_INVALID_STATE});
    EXPECT_EQ(lastStatuses.count(kTxTid), 0u);
    EXPECT_EQ(platform.mTransmitCount, 0u);

    // The frame is transmitted at its target time and completed exactly once.
    platform.GoInMs(10);
    EXPECT_EQ(platform.mTransmitCount, 1u);
    EXPECT_EQ(lastStatuses[kTxTid], std::vector<unsigned int>{SPINEL_STATUS_OK});
}

TEST(RadioSpinelTransmit, shouldRejectStreamRawDuringPendingTransmit)
{
    class PendingTxPlatform : public FakeCoprocessorPlatform
    {
    public:
        otError Transmit(otRadioFrame *aFrame) override
        {
            mTransmitCount++;
            mTxFrame      = aFrame;
            mTransmitting = true;
            mTxPsdu.assign(aFrame->mPsdu, aFrame->mPsdu + aFrame->mLength);
            otPlatRadioTxStarted(FakePlatform::CurrentInstance(), aFrame);
            return OT_ERROR_NONE;
        }

        // The radio cannot sleep while a frame is on air.
        otError RadioSleep(void) override { return mTransmitting ? OT_ERROR_BUSY : OT_ERROR_NONE; }

        void CompleteTransmit(void)
        {
            mTransmitting = false;
            otPlatRadioTxDone(FakePlatform::CurrentInstance(), mTxFrame, nullptr, OT_ERROR_NONE);
        }

        std::vector<uint8_t> GetInFlightPsdu(void) const
        {
            return std::vector<uint8_t>(mTxFrame->mPsdu, mTxFrame->mPsdu + mTxFrame->mLength);
        }

        uint32_t             mTransmitCount = 0;
        bool                 mTransmitting  = false;
        otRadioFrame        *mTxFrame       = nullptr;
        std::vector<uint8_t> mTxPsdu;
    };

    PendingTxPlatform                                 platform;
    uint8_t                                           frameBuffer[OT_RADIO_FRAME_MAX_SIZE];
    Mac::TxFrame                                      txFrame{};
    Mac::TxFrame::ParseInfo                           frameInfo;
    std::vector<uint8_t>                              firstPsdu;
    std::vector<uint8_t>                              secondPsdu;
    std::map<spinel_tid_t, std::vector<unsigned int>> lastStatuses;

    constexpr spinel_tid_t kFirstTid       = 1;
    constexpr spinel_tid_t kDelayedTid     = 2;
    constexpr spinel_tid_t kOnAirTid       = 3;
    constexpr spinel_tid_t kSecondTid      = 4;
    constexpr spinel_tid_t kNoResponseTid  = 0;
    constexpr spinel_tid_t kAfterTid0Tid   = 5;
    constexpr spinel_tid_t kToggledTid     = 6;
    constexpr spinel_tid_t kPhyOffTid      = 7;
    constexpr spinel_tid_t kPhyOnTid       = 8;
    constexpr spinel_tid_t kAfterPhyTid    = 9;
    constexpr uint8_t      kChannel        = 11;
    constexpr uint8_t      kFirstSequence  = 0x10;
    constexpr uint8_t      kSecondSequence = 0x20;

    auto sendStreamRaw = [&platform](spinel_tid_t aTid, const std::vector<uint8_t> &aPsdu, uint32_t aTxDelay) {
        return SendCommand(
            platform, SPINEL_CMD_PROP_VALUE_SET, SPINEL_PROP_STREAM_RAW, aTid,
            SPINEL_DATATYPE_DATA_WLEN_S SPINEL_DATATYPE_UINT8_S SPINEL_DATATYPE_UINT8_S SPINEL_DATATYPE_UINT8_S
                SPINEL_DATATYPE_BOOL_S SPINEL_DATATYPE_BOOL_S SPINEL_DATATYPE_BOOL_S SPINEL_DATATYPE_BOOL_S
                    SPINEL_DATATYPE_UINT32_S SPINEL_DATATYPE_UINT32_S,
            aPsdu.data(), static_cast<uint16_t>(aPsdu.size()), kChannel, /* aMaxCsmaBackoffs */ 0,
            /* aMaxFrameRetries */ 0, /* aCsmaCaEnabled */ false, /* aIsHeaderUpdated */ false, /* aIsARetx */ false,
            /* aIsSecurityProcessed */ false, aTxDelay, static_cast<uint32_t>(platform.GetNow()));
    };

    txFrame.mPsdu = frameBuffer;

    {
        Mac::TxFrame::BuildInfo buildInfo;
        constexpr uint8_t       kDstAddr[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};

        buildInfo.mType    = Mac::Frame::kTypeData;
        buildInfo.mVersion = Mac::Frame::kVersion2006;
        buildInfo.mAddrs.mSource.SetShort(0xac00);
        buildInfo.mAddrs.mDestination.SetExtended(kDstAddr);
        buildInfo.mPanIds.SetSource(0x1234);
        buildInfo.mPanIds.SetDestination(0x4321);
        buildInfo.mSecurityLevel = Mac::Frame::kSecurityNone;

        txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    }

    ASSERT_EQ(frameInfo.ParseFrom(txFrame, Mac::Frame::kParseAddrFields), kErrorNone);
    frameInfo.WriteSequenceNum(kFirstSequence);
    firstPsdu.assign(txFrame.mPsdu, txFrame.mPsdu + txFrame.mLength);
    frameInfo.WriteSequenceNum(kSecondSequence);
    secondPsdu.assign(txFrame.mPsdu, txFrame.mPsdu + txFrame.mLength);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);

    platform.mSpinelInterface.mFrameObserver = [&lastStatuses](const uint8_t *aFrame, uint16_t aLength) {
        uint8_t      header;
        unsigned int command;
        unsigned int key;
        unsigned int status;

        if ((spinel_datatype_unpack(aFrame, aLength,
                                    SPINEL_DATATYPE_UINT8_S SPINEL_DATATYPE_UINT_PACKED_S SPINEL_DATATYPE_UINT_PACKED_S
                                        SPINEL_DATATYPE_UINT_PACKED_S,
                                    &header, &command, &key, &status) > 0) &&
            (key == SPINEL_PROP_LAST_STATUS))
        {
            lastStatuses[SPINEL_HEADER_GET_TID(header)].push_back(status);
        }
    };

    // The first frame waits in `SubMac` for its target TX time, 5 ms from now.
    ASSERT_EQ(sendStreamRaw(kFirstTid, firstPsdu, /* aTxDelay */ 5000), kErrorNone);
    platform.GoInUs(1000);
    EXPECT_EQ(platform.mTransmitCount, 0u);

    // A second frame is rejected and does not replace the waiting frame.
    ASSERT_EQ(sendStreamRaw(kDelayedTid, secondPsdu, /* aTxDelay */ 0), kErrorNone);
    platform.GoInUs(1);
    EXPECT_EQ(lastStatuses[kDelayedTid], std::vector<unsigned int>{SPINEL_STATUS_INVALID_STATE});
    EXPECT_EQ(platform.mTransmitCount, 0u);

    platform.GoInMs(10);
    ASSERT_EQ(platform.mTransmitCount, 1u);
    EXPECT_EQ(platform.mTxPsdu, firstPsdu);

    // While the first frame is on air, a second frame is rejected and does not modify the frame in use.
    ASSERT_EQ(sendStreamRaw(kOnAirTid, secondPsdu, /* aTxDelay */ 0), kErrorNone);
    platform.GoInUs(1);
    EXPECT_EQ(lastStatuses[kOnAirTid], std::vector<unsigned int>{SPINEL_STATUS_INVALID_STATE});
    EXPECT_EQ(platform.mTransmitCount, 1u);
    EXPECT_EQ(platform.GetInFlightPsdu(), firstPsdu);

    platform.CompleteTransmit();
    platform.GoInUs(1);
    EXPECT_EQ(lastStatuses[kFirstTid], std::vector<unsigned int>{SPINEL_STATUS_OK});

    // Once the first transmission is done, the second frame is accepted.
    ASSERT_EQ(sendStreamRaw(kSecondTid, secondPsdu, /* aTxDelay */ 0), kErrorNone);
    platform.GoInUs(1);
    ASSERT_EQ(platform.mTransmitCount, 2u);
    EXPECT_EQ(platform.mTxPsdu, secondPsdu);

    platform.CompleteTransmit();
    platform.GoInUs(1);
    EXPECT_EQ(lastStatuses[kSecondTid], std::vector<unsigned int>{SPINEL_STATUS_OK});

    // A first frame sent with TID 0 gets no TX done, but a second frame is still rejected while it is on air.
    ASSERT_EQ(sendStreamRaw(kNoResponseTid, firstPsdu, /* aTxDelay */ 0), kErrorNone);
    platform.GoInUs(1);
    ASSERT_EQ(platform.mTransmitCount, 3u);

    ASSERT_EQ(sendStreamRaw(kAfterTid0Tid, secondPsdu, /* aTxDelay */ 0), kErrorNone);
    platform.GoInUs(1);
    EXPECT_EQ(lastStatuses[kAfterTid0Tid], std::vector<unsigned int>{SPINEL_STATUS_INVALID_STATE});
    EXPECT_EQ(platform.mTransmitCount, 3u);
    EXPECT_EQ(platform.GetInFlightPsdu(), firstPsdu);

    platform.CompleteTransmit();
    platform.GoInUs(1);

    // Disabling the PHY while a frame is on air fails to put the radio to sleep, so the transmission continues. After
    // re-enabling the PHY, a second frame is still rejected and does not modify the frame in use.
    ASSERT_EQ(sendStreamRaw(kToggledTid, firstPsdu, /* aTxDelay */ 0), kErrorNone);
    platform.GoInUs(1);
    ASSERT_EQ(platform.mTransmitCount, 4u);

    ASSERT_EQ(SendCommand(platform, SPINEL_CMD_PROP_VALUE_SET, SPINEL_PROP_PHY_ENABLED, kPhyOffTid,
                          SPINEL_DATATYPE_BOOL_S, false),
              kErrorNone);
    platform.GoInUs(1);
    ASSERT_EQ(SendCommand(platform, SPINEL_CMD_PROP_VALUE_SET, SPINEL_PROP_PHY_ENABLED, kPhyOnTid,
                          SPINEL_DATATYPE_BOOL_S, true),
              kErrorNone);
    platform.GoInUs(1);

    ASSERT_EQ(sendStreamRaw(kAfterPhyTid, secondPsdu, /* aTxDelay */ 0), kErrorNone);
    platform.GoInUs(1);
    EXPECT_EQ(lastStatuses[kAfterPhyTid], std::vector<unsigned int>{SPINEL_STATUS_INVALID_STATE});
    EXPECT_EQ(platform.mTransmitCount, 4u);
    EXPECT_EQ(platform.GetInFlightPsdu(), firstPsdu);

    platform.CompleteTransmit();
    platform.GoInUs(1);
}

#if OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0
TEST(RadioSpinelTransmit, shouldAbortTxOnTimeoutWhenRcpRestorationDisabled)
{
    class NoTxDonePlatform : public FakeCoprocessorPlatform
    {
    public:
        otError Transmit(otRadioFrame *aFrame) override
        {
            mTxFrame = aFrame;

            return OT_ERROR_NONE;
        }

        void ClearPendingRcpTx(void)
        {
            if (mTxFrame != nullptr)
            {
                otPlatRadioTxDone(FakePlatform::CurrentInstance(), mTxFrame, nullptr, OT_ERROR_ABORT);
                mTxFrame = nullptr;
            }
        }

        otRadioFrame *mTxFrame = nullptr;
    };

    struct TxDoneResult
    {
        uint32_t mCount    = 0;
        Error    mError    = kErrorNone;
        bool     mHadAck   = false;
        uint16_t mTxLength = 0;
    };

    static constexpr uint8_t  kChannel     = 11;
    static constexpr uint32_t kNumTimeouts = 16;
    static constexpr uint64_t kTxWaitTimeUs =
        static_cast<uint64_t>(OPENTHREAD_SPINEL_CONFIG_RCP_TX_WAIT_TIME_SECS) * OT_US_PER_S;

    static TxDoneResult sResult;

    NoTxDonePlatform             platform;
    Spinel::RadioSpinelCallbacks callbacks{};
    uint8_t                      frameBuffer[OT_RADIO_FRAME_MAX_SIZE]{};
    Mac::TxFrame                 txFrame{};

    sResult = {};

    callbacks.mReceiveDone    = [](otInstance *, otRadioFrame *, Error) {};
    callbacks.mEnergyScanDone = [](otInstance *, int8_t) {};
    callbacks.mTxStarted      = [](otInstance *, otRadioFrame *) {};
    callbacks.mTransmitDone   = [](otInstance *, otRadioFrame *aFrame, otRadioFrame *aAckFrame, Error aError) {
        sResult.mCount++;
        sResult.mError    = aError;
        sResult.mHadAck   = (aAckFrame != nullptr);
        sResult.mTxLength = (aFrame != nullptr) ? aFrame->mLength : 0;
    };

    txFrame.mPsdu = frameBuffer;

    {
        Mac::TxFrame::BuildInfo buildInfo;

        buildInfo.mType    = Mac::Frame::kTypeData;
        buildInfo.mVersion = Mac::Frame::kVersion2006;
        buildInfo.mAddrs.mSource.SetShort(0xac00);
        buildInfo.mAddrs.mDestination.SetShort(Mac::kShortAddrBroadcast);
        buildInfo.mPanIds.SetSource(0x1234);
        buildInfo.mPanIds.SetDestination(0x4321);
        buildInfo.mSecurityLevel = Mac::Frame::kSecurityNone;

        txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    }

    txFrame.mChannel = kChannel;

    platform.mRadioSpinel.SetCallbacks(callbacks);
    platform.mRadioSpinel.SetRcpRestorationEnabled(false);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Receive(kChannel), kErrorNone);

    // Repeat across 16 timed-out transmissions (exceeding the 15 non-zero 4-bit Spinel TIDs)
    // to verify that TX timeout aborts cleanly, frees the Spinel TID, does not spin on
    // subsequent `Process()` ticks, and does not leave `mRcpFailure` set for `Set()`/`Get()`.
    for (uint32_t i = 1; i <= kNumTimeouts; i++)
    {
        ASSERT_EQ(platform.mRadioSpinel.Transmit(txFrame), kErrorNone);
        platform.GoInMs(1);
        ASSERT_NE(platform.mTxFrame, nullptr);
        EXPECT_EQ(platform.mRadioSpinel.GetState(), OT_RADIO_STATE_TRANSMIT);

        platform.GoInUs(kTxWaitTimeUs);

        // First `Process()` detects TX timeout and transitions to `kStateTransmitDone`.
        platform.mRadioSpinel.Process(nullptr);
        EXPECT_TRUE(platform.mRadioSpinel.IsTransmitDone());
        EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpTimeoutCount, i);
        EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 0u);

        // Next `Process()` transitions to `OT_RADIO_STATE_RECEIVE` and invokes `mTransmitDone` once.
        platform.mRadioSpinel.Process(nullptr);
        EXPECT_FALSE(platform.mRadioSpinel.IsTransmitDone());
        EXPECT_EQ(platform.mRadioSpinel.GetState(), OT_RADIO_STATE_RECEIVE);
        EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
        EXPECT_EQ(sResult.mCount, i);
        EXPECT_EQ(sResult.mError, kErrorAbort);
        EXPECT_FALSE(sResult.mHadAck);
        EXPECT_EQ(sResult.mTxLength, txFrame.mLength);

        // Subsequent `Process()` calls must not re-trigger TX timeout or invoke `mTransmitDone` again.
        platform.GoInUs(kTxWaitTimeUs);
        platform.mRadioSpinel.Process(nullptr);
        platform.mRadioSpinel.Process(nullptr);
        EXPECT_EQ(sResult.mCount, i);
        EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpTimeoutCount, i);
        EXPECT_EQ(platform.mRadioSpinel.GetState(), OT_RADIO_STATE_RECEIVE);

        // Property `Set()` and `Get()` calls must succeed and not spin on `mRcpFailure`.
        EXPECT_EQ(platform.mRadioSpinel.SetShortAddress(static_cast<uint16_t>(i)), kErrorNone);
        EXPECT_EQ(platform.mRadioSpinel.SetPromiscuous((i & 1) != 0), kErrorNone);
        EXPECT_NE(platform.mRadioSpinel.GetRadioChannelMask(false), 0u);

        // Reset the stalled simulated RCP radio TX before the next iteration; the late RCP TX-done
        // response must be ignored now that `mTxRadioTid` has been freed.
        platform.ClearPendingRcpTx();
        platform.GoInMs(1);
        platform.mRadioSpinel.Process(nullptr);
        EXPECT_EQ(sResult.mCount, i);
    }
}
#endif // OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0

class EnergyScanPlatform : public FakeCoprocessorPlatform
{
public:
    EnergyScanPlatform()
        : FakeCoprocessorPlatform(OT_RADIO_CAPS_ENERGY_SCAN, true)
    {
        Spinel::RadioSpinelCallbacks callbacks{};

        callbacks.mReceiveDone  = [](otInstance *, otRadioFrame *, Error) {};
        callbacks.mTransmitDone = [](otInstance *, otRadioFrame *, otRadioFrame *, Error aError) {
            static_cast<EnergyScanPlatform &>(CurrentPlatform()).mTxResults.push_back(aError);
        };
        callbacks.mTxStarted      = [](otInstance *, otRadioFrame *) {};
        callbacks.mEnergyScanDone = [](otInstance *, int8_t aRssi) {
            auto &platform = static_cast<EnergyScanPlatform &>(CurrentPlatform());

            platform.mResults.push_back(aRssi);
            if (platform.mStartNextScan && platform.mResults.size() == 1)
            {
                EXPECT_EQ(platform.mRadioSpinel.EnergyScan(19, 20), kErrorNone);
            }
        };
        mRadioSpinel.SetCallbacks(callbacks);
    }

    otError EnergyScan(uint8_t aChannel, uint16_t aDuration) override
    {
        mScans.emplace_back(aChannel, aDuration);
        return mScanError;
    }

    otError Transmit(otRadioFrame *aFrame) override
    {
        mTxFrame = aFrame;
        return FakePlatform::Transmit(aFrame);
    }

    otError RadioSleep(void) override { return mSleepError; }

    void ReceiveResult(uint8_t aChannel, int8_t aRssi)
    {
        uint8_t        frame[16];
        spinel_ssize_t length =
            spinel_datatype_pack(frame, sizeof(frame), "CiiCc", SPINEL_HEADER_FLAG, SPINEL_CMD_PROP_VALUE_IS,
                                 SPINEL_PROP_MAC_ENERGY_SCAN_RESULT, aChannel, aRssi);

        ASSERT_GT(length, 0);
        ReceiveFrame(frame, static_cast<uint16_t>(length));
    }

    void ReceiveFrame(const uint8_t *aFrame, uint16_t aLength)
    {
        Spinel::FrameBuffer<64> buffer;
        Hdlc::Encoder           encoder(buffer);

        ASSERT_EQ(encoder.BeginFrame(), kErrorNone);
        ASSERT_EQ(encoder.Encode(aFrame, aLength), kErrorNone);
        ASSERT_EQ(encoder.EndFrame(), kErrorNone);
        mSpinelInterface.Receive(buffer.GetFrame(), buffer.GetLength());
        Process();
    }

    void Process(void)
    {
        mSpinelDriver.Process(nullptr);
        mRadioSpinel.Process(nullptr);
    }

    std::vector<int8_t>                       mResults;
    std::vector<Error>                        mTxResults;
    std::vector<std::pair<uint8_t, uint16_t>> mScans;
    otRadioFrame                             *mTxFrame       = nullptr;
    otError                                   mScanError     = kErrorNone;
    otError                                   mSleepError    = kErrorNone;
    bool                                      mStartNextScan = false;
};

TEST(RadioSpinelEnergyScan, disableCancelsScanTimeout)
{
    EnergyScanPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    platform.GoInMs(100 + OPENTHREAD_SPINEL_CONFIG_RCP_ENERGY_SCAN_WAIT_TIME_SECS * 1000);
    platform.Process();
    EXPECT_TRUE(platform.mResults.empty());
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpTimeoutCount, 0u);
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 0u);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(19, 20), kErrorNone);
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -70);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({-70}));
}

TEST(RadioSpinelEnergyScan, rejectsScanWhileDisabled)
{
    EnergyScanPlatform platform;

    EXPECT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorInvalidState);
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    EXPECT_TRUE(platform.mScans.empty());
    EXPECT_EQ(platform.mRadioSpinel.Set(SPINEL_PROP_MAC_SCAN_STATE, SPINEL_DATATYPE_UINT8_S, SPINEL_SCAN_STATE_ENERGY),
              kErrorInvalidState);
}

TEST(RadioSpinelEnergyScan, rejectsDuplicateWithoutDisruptingActiveScan)
{
    EnergyScanPlatform platform;
    uint64_t           deadline;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    deadline = platform.mRadioSpinel.GetNextRadioOperationDeadline();
    EXPECT_EQ(platform.mRadioSpinel.EnergyScan(19, 200), kErrorBusy);
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), deadline);
    EXPECT_EQ(platform.mScans.size(), 1u);
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -80);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({-80}));
}

TEST(RadioSpinelEnergyScan, scanDoesNotChangeReceiveChannel)
{
    EnergyScanPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Receive(15), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -80);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.GetReceiveChannel(), 15);
    ASSERT_EQ(platform.mRadioSpinel.Receive(18), kErrorNone);
    EXPECT_EQ(platform.GetReceiveChannel(), 18);
}

#if OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT == 0
TEST(RadioSpinelEnergyScan, missingResultTimesOutAfterScanDuration)
{
    EnergyScanPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 3000), kErrorNone);
    platform.GoInMs(3000 + OPENTHREAD_SPINEL_CONFIG_RCP_ENERGY_SCAN_WAIT_TIME_SECS * 1000 - 1);
    platform.Process();
    EXPECT_TRUE(platform.mResults.empty());
    EXPECT_EXIT(
        {
            platform.GoInMs(1);
            platform.Process();
        },
        ::testing::ExitedWithCode(OT_EXIT_RADIO_SPINEL_NO_RESPONSE), ".*");
}
#endif

#if OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0
TEST(RadioSpinelEnergyScan, disabledScanIsNotRestartedAfterRcpRecovery)
{
    EnergyScanPlatform platform;
    uint8_t            frame[16];
    spinel_ssize_t     length;
    bool               droppedResponse = false;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    platform.mSpinelInterface.mFrameFilter = [&](const uint8_t *aFrame, uint16_t aLength) {
        uint8_t      header;
        unsigned int command;
        unsigned int key;

        if (!droppedResponse && spinel_datatype_unpack(aFrame, aLength, "Cii", &header, &command, &key) > 0 &&
            SPINEL_HEADER_GET_TID(header) != 0 && command == SPINEL_CMD_PROP_VALUE_IS && key == SPINEL_PROP_PHY_ENABLED)
        {
            droppedResponse = true;
            return false;
        }

        return true;
    };

    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    EXPECT_TRUE(droppedResponse);
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 1u);
    EXPECT_EQ(platform.mScans.size(), 1u);
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    EXPECT_TRUE(platform.mResults.empty());

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    length = spinel_datatype_pack(frame, sizeof(frame), "Ciii", SPINEL_HEADER_FLAG, SPINEL_CMD_PROP_VALUE_IS,
                                  SPINEL_PROP_LAST_STATUS, SPINEL_STATUS_RESET_POWER_ON);
    ASSERT_GT(length, 0);
    platform.ReceiveFrame(frame, static_cast<uint16_t>(length));
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 2u);
    EXPECT_EQ(platform.mScans.size(), 1u);
    EXPECT_TRUE(platform.mResults.empty());
}

#if !OPENTHREAD_SPINEL_CONFIG_SKIP_RESET_IF_READY
TEST(RadioSpinelEnergyScan, unexpectedResetRestartsPendingScan)
{
    EnergyScanPlatform platform;
    uint8_t            frame[16];
    spinel_ssize_t     length;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    length = spinel_datatype_pack(frame, sizeof(frame), "Ciii", SPINEL_HEADER_FLAG, SPINEL_CMD_PROP_VALUE_IS,
                                  SPINEL_PROP_LAST_STATUS, SPINEL_STATUS_RESET_POWER_ON);
    ASSERT_GT(length, 0);
    platform.ReceiveFrame(frame, static_cast<uint16_t>(length));
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 1u);
    ASSERT_EQ(platform.mScans.size(), 2u);
    EXPECT_EQ(platform.mScans[1], platform.mScans[0]);
    EXPECT_NE(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -80);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({-80}));
}
#endif // !OPENTHREAD_SPINEL_CONFIG_SKIP_RESET_IF_READY

TEST(RadioSpinelEnergyScan, missingResultRestoresRcpAndReportsInvalid)
{
    EnergyScanPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    ASSERT_EQ(platform.mScans.size(), 1u);
    EXPECT_EQ(platform.mScans[0].first, 18);
    EXPECT_EQ(platform.mScans[0].second, 100);
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -90);
    platform.GoInMs(1);
    platform.mSpinelDriver.ClearRxBuffer();
    platform.GoInMs(100 + OPENTHREAD_SPINEL_CONFIG_RCP_ENERGY_SCAN_WAIT_TIME_SECS * 1000);
    platform.Process();
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpTimeoutCount, 1u);
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 1u);
    EXPECT_EQ(platform.mScans.size(), 1u);
    EXPECT_TRUE(platform.mResults.empty());
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), 0u);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({OT_RADIO_RSSI_INVALID}));
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    platform.GoInMs(3000);
    platform.Process();
    EXPECT_EQ(platform.mResults.size(), 1u);
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpTimeoutCount, 1u);
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 1u);
}

#if OPENTHREAD_CONFIG_MULTIPAN_RCP_ENABLE && OPENTHREAD_SPINEL_CONFIG_SKIP_RESET_IF_READY
TEST(RadioSpinelEnergyScan, resetsSharedRcpInterfaceAfterStuckScan)
{
    EnergyScanPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    platform.GoInMs(100 + OPENTHREAD_SPINEL_CONFIG_RCP_ENERGY_SCAN_WAIT_TIME_SECS * 1000);
    platform.Process();
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpTimeoutCount, 1u);
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 1u);
    EXPECT_EQ(platform.mScans.size(), 1u);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({OT_RADIO_RSSI_INVALID}));
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(19, 20), kErrorNone);
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -70);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({OT_RADIO_RSSI_INVALID, -70}));
}

TEST(RadioSpinelEnergyScan, unexpectedResetReportsInvalidWhenRcpStillHasAnActiveScan)
{
    EnergyScanPlatform platform;
    uint8_t            frame[16];
    spinel_ssize_t     length;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    length = spinel_datatype_pack(frame, sizeof(frame), "Ciii", SPINEL_HEADER_FLAG, SPINEL_CMD_PROP_VALUE_IS,
                                  SPINEL_PROP_LAST_STATUS, SPINEL_STATUS_RESET_POWER_ON);
    ASSERT_GT(length, 0);
    platform.ReceiveFrame(frame, static_cast<uint16_t>(length));
    EXPECT_EQ(platform.mScans.size(), 1u);
    EXPECT_TRUE(platform.mResults.empty());
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({OT_RADIO_RSSI_INVALID}));
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 1u);
}

TEST(RadioSpinelTransmit, timeoutResetsSharedInterfaceBeforeNextTransmit)
{
    EnergyScanPlatform      platform;
    uint8_t                 frameBuffer[OT_RADIO_FRAME_MAX_SIZE];
    Mac::TxFrame            txFrame{};
    Mac::TxFrame::BuildInfo buildInfo;

    txFrame.mPsdu            = frameBuffer;
    buildInfo.mType          = Mac::Frame::kTypeData;
    buildInfo.mVersion       = Mac::Frame::kVersion2006;
    buildInfo.mSecurityLevel = Mac::Frame::kSecurityNone;
    buildInfo.mAddrs.mSource.SetShort(0x1234);
    buildInfo.mAddrs.mDestination.SetShort(0xffff);
    buildInfo.mPanIds.SetSource(0xabcd);
    buildInfo.mPanIds.SetDestination(0xabcd);
    txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    txFrame.mChannel = 11;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Receive(11), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Transmit(txFrame), kErrorNone);
    platform.GoInMs(OPENTHREAD_SPINEL_CONFIG_RCP_TX_WAIT_TIME_SECS * 1000);
    ASSERT_NE(platform.mTxFrame, nullptr);
    platform.Process();
    platform.Process();
    EXPECT_EQ(platform.mTxResults, std::vector<Error>({kErrorAbort}));

    // A late completion before the next transmit must not complete the old request again.
    otPlatRadioTxDone(FakePlatform::CurrentInstance(), platform.mTxFrame, nullptr, OT_ERROR_NONE);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mTxResults.size(), 1u);

    platform.mTxFrame = nullptr;
    ASSERT_EQ(platform.mRadioSpinel.Transmit(txFrame), kErrorNone);
    platform.GoInMs(1);
    ASSERT_NE(platform.mTxFrame, nullptr);
    otPlatRadioTxDone(FakePlatform::CurrentInstance(), platform.mTxFrame, nullptr, OT_ERROR_NONE);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mTxResults, std::vector<Error>({kErrorAbort, kErrorNone}));
}

TEST(RadioSpinelTransmit, busyRadioCannotBeResetByDisablingSharedInterface)
{
    EnergyScanPlatform      platform;
    uint8_t                 frameBuffer[OT_RADIO_FRAME_MAX_SIZE];
    Mac::TxFrame            txFrame{};
    Mac::TxFrame::BuildInfo buildInfo;

    txFrame.mPsdu            = frameBuffer;
    buildInfo.mType          = Mac::Frame::kTypeData;
    buildInfo.mVersion       = Mac::Frame::kVersion2006;
    buildInfo.mSecurityLevel = Mac::Frame::kSecurityNone;
    buildInfo.mAddrs.mSource.SetShort(0x1234);
    buildInfo.mAddrs.mDestination.SetShort(0xffff);
    buildInfo.mPanIds.SetSource(0xabcd);
    buildInfo.mPanIds.SetDestination(0xabcd);
    txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
    txFrame.mChannel = 11;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Receive(11), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Transmit(txFrame), kErrorNone);
    platform.GoInMs(1);
    ASSERT_NE(platform.mTxFrame, nullptr);
    platform.mSleepError = kErrorBusy;
    platform.GoInMs(OPENTHREAD_SPINEL_CONFIG_RCP_TX_WAIT_TIME_SECS * 1000);
    platform.Process();
    platform.Process();
    EXPECT_EQ(platform.mTxResults, std::vector<Error>({kErrorAbort}));

    // RCP SubMac remains in the transmit state after the platform rejects sleep.
    EXPECT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorInvalidState);
}
#endif // OPENTHREAD_CONFIG_MULTIPAN_RCP_ENABLE && OPENTHREAD_SPINEL_CONFIG_SKIP_RESET_IF_READY

TEST(RadioSpinelEnergyScan, timeoutCallbackCanStartNextChannel)
{
    EnergyScanPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    platform.GoInMs(100 + OPENTHREAD_SPINEL_CONFIG_RCP_ENERGY_SCAN_WAIT_TIME_SECS * 1000);
    platform.Process();

    EXPECT_TRUE(platform.mResults.empty());
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), 0u);
    EXPECT_EQ(platform.mRadioSpinel.EnergyScan(19, 20), kErrorBusy);

    platform.mStartNextScan = true;
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({OT_RADIO_RSSI_INVALID}));
    ASSERT_EQ(platform.mScans.size(), 2u);
    EXPECT_EQ(platform.mScans.back().first, 19);
    platform.ReceiveResult(18, -80);
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({OT_RADIO_RSSI_INVALID}));
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -70);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({OT_RADIO_RSSI_INVALID, -70}));
}

TEST(RadioSpinelEnergyScan, disableCancelsPendingInvalidResult)
{
    EnergyScanPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    platform.GoInMs(100 + OPENTHREAD_SPINEL_CONFIG_RCP_ENERGY_SCAN_WAIT_TIME_SECS * 1000);
    platform.Process();
    ASSERT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), 0u);
    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    platform.Process();
    EXPECT_TRUE(platform.mResults.empty());
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
}

TEST(RadioSpinelEnergyScan, pendingResultWaitsForAnotherRcpRecovery)
{
    EnergyScanPlatform platform;
    uint8_t            frame[16];
    spinel_ssize_t     length;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    platform.GoInMs(100 + OPENTHREAD_SPINEL_CONFIG_RCP_ENERGY_SCAN_WAIT_TIME_SECS * 1000);
    platform.Process();
    ASSERT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), 0u);

    length = spinel_datatype_pack(frame, sizeof(frame), "Ciii", SPINEL_HEADER_FLAG, SPINEL_CMD_PROP_VALUE_IS,
                                  SPINEL_PROP_LAST_STATUS, SPINEL_STATUS_RESET_POWER_ON);
    ASSERT_GT(length, 0);
    platform.ReceiveFrame(frame, static_cast<uint16_t>(length));
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 2u);
    EXPECT_TRUE(platform.mResults.empty());
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({OT_RADIO_RSSI_INVALID}));
}

TEST(RadioSpinelEnergyScan, failedRecoveryDuringStartReturnsErrorWithoutCallback)
{
    EnergyScanPlatform platform;
    bool               droppedResponse = false;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    platform.mSpinelInterface.mFrameFilter = [&](const uint8_t *aFrame, uint16_t aLength) {
        uint8_t      header;
        unsigned int command;
        unsigned int key;

        if (!droppedResponse && spinel_datatype_unpack(aFrame, aLength, "Cii", &header, &command, &key) > 0 &&
            SPINEL_HEADER_GET_TID(header) != 0 && command == SPINEL_CMD_PROP_VALUE_IS &&
            key == SPINEL_PROP_MAC_SCAN_STATE)
        {
            droppedResponse     = true;
            platform.mScanError = kErrorBusy;
            return false;
        }

        return true;
    };

    EXPECT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorResponseTimeout);
    EXPECT_TRUE(droppedResponse);
    EXPECT_TRUE(platform.mResults.empty());
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    platform.Process();
    EXPECT_TRUE(platform.mResults.empty());
}

TEST(RadioSpinelEnergyScan, failedRecoveryOfStartedScanReportsInvalid)
{
    for (bool nestedTimeout : {false, true})
    {
        EnergyScanPlatform platform;
        uint8_t            frame[16];
        spinel_ssize_t     length;
        bool               droppedResponse = false;

        SCOPED_TRACE(nestedTimeout);
        ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
        ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
        otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -80);
        platform.GoInMs(1);
        platform.mSpinelDriver.ClearRxBuffer();

        if (nestedTimeout)
        {
            platform.mSpinelInterface.mFrameFilter = [&](const uint8_t *aFrame, uint16_t aLength) {
                uint8_t      header;
                unsigned int command;
                unsigned int key;

                if (spinel_datatype_unpack(aFrame, aLength, "Cii", &header, &command, &key) <= 0 ||
                    command != SPINEL_CMD_PROP_VALUE_IS)
                {
                    return true;
                }

                // The fake RCP and host share a logger, so forwarding RCP logs back
                // to the host can cause a feedback loop during a response timeout.
                if (key == SPINEL_PROP_STREAM_LOG || key == SPINEL_PROP_STREAM_DEBUG)
                {
                    return false;
                }

                if (!droppedResponse && SPINEL_HEADER_GET_TID(header) != 0 && key == SPINEL_PROP_MAC_SCAN_STATE)
                {
                    droppedResponse     = true;
                    platform.mScanError = kErrorBusy;
                    return false;
                }

                return true;
            };
        }
        else
        {
            platform.mScanError = kErrorBusy;
        }

        length = spinel_datatype_pack(frame, sizeof(frame), "Ciii", SPINEL_HEADER_FLAG, SPINEL_CMD_PROP_VALUE_IS,
                                      SPINEL_PROP_LAST_STATUS, SPINEL_STATUS_RESET_POWER_ON);
        ASSERT_GT(length, 0);
        platform.ReceiveFrame(frame, static_cast<uint16_t>(length));
        EXPECT_EQ(droppedResponse, nestedTimeout);
        EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, nestedTimeout ? 2u : 1u);
        EXPECT_TRUE(platform.mResults.empty());
        platform.Process();
        EXPECT_EQ(platform.mResults, std::vector<int8_t>({OT_RADIO_RSSI_INVALID}));
        platform.Process();
        EXPECT_EQ(platform.mResults.size(), 1u);
        EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    }
}

TEST(RadioSpinelEnergyScan, lostStartResponseRecoversBeforeReturningSuccess)
{
    EnergyScanPlatform platform;
    bool               droppedResponse = false;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    platform.mSpinelInterface.mFrameFilter = [&](const uint8_t *aFrame, uint16_t aLength) {
        uint8_t      header;
        unsigned int command;
        unsigned int key;

        if (!droppedResponse && spinel_datatype_unpack(aFrame, aLength, "Cii", &header, &command, &key) > 0 &&
            SPINEL_HEADER_GET_TID(header) != 0 && command == SPINEL_CMD_PROP_VALUE_IS &&
            key == SPINEL_PROP_MAC_SCAN_STATE)
        {
            droppedResponse = true;
            return false;
        }

        return true;
    };

    EXPECT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    EXPECT_TRUE(droppedResponse);
    ASSERT_EQ(platform.mScans.size(), 2u);
    EXPECT_TRUE(platform.mResults.empty());
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -80);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({-80}));
}

TEST(RadioSpinelEnergyScan, timeoutReportsInvalidWhenRestorationDisabled)
{
    EnergyScanPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    platform.mRadioSpinel.SetRcpRestorationEnabled(false);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -80);
    platform.GoInMs(1);
    platform.mSpinelDriver.ClearRxBuffer();
    platform.GoInMs(100 + OPENTHREAD_SPINEL_CONFIG_RCP_ENERGY_SCAN_WAIT_TIME_SECS * 1000);
    platform.Process();
    EXPECT_TRUE(platform.mResults.empty());
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpTimeoutCount, 1u);
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 0u);
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), 0u);
    EXPECT_EQ(platform.mRadioSpinel.EnergyScan(19, 20), kErrorBusy);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({OT_RADIO_RSSI_INVALID}));
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    EXPECT_EQ(platform.mScans.size(), 1u);
    platform.Process();
    EXPECT_EQ(platform.mResults.size(), 1u);

    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(19, 20), kErrorNone);
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -70);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({OT_RADIO_RSSI_INVALID, -70}));
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpTimeoutCount, 1u);
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 0u);
}
#endif // OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0

TEST(RadioSpinelEnergyScan, callbackCanStartNextChannel)
{
    EnergyScanPlatform platform;
#if OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0
    uint64_t deadline;
#endif

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    platform.ReceiveResult(18, -80);
    EXPECT_TRUE(platform.mResults.empty());
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
#if OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0
    deadline = platform.mRadioSpinel.GetNextRadioOperationDeadline();
    platform.ReceiveResult(19, -70);
    EXPECT_TRUE(platform.mResults.empty());
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), deadline);
#endif
    platform.mStartNextScan = true;
    platform.GoInMs(100);
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -80);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mResults.size(), 1u);
    EXPECT_NE(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    platform.GoInMs(20);
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -70);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({-80, -70}));
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    platform.ReceiveResult(19, -90);
    platform.GoInMs(3000);
    platform.Process();
    EXPECT_EQ(platform.mResults.size(), 2u);
}

TEST(RadioSpinelEnergyScan, failedStartsDoNotArmTimeout)
{
    EnergyScanPlatform platform;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    platform.mSpinelInterface.mSendError = kErrorNoBufs;
    EXPECT_NE(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    platform.GoInMs(3000);
    platform.Process();
    EXPECT_TRUE(platform.mResults.empty());

    platform.mSpinelInterface.mSendError = kErrorNone;
    platform.mScanError                  = kErrorFailed;
    EXPECT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorFailed);
    EXPECT_EQ(platform.mRadioSpinel.GetNextRadioOperationDeadline(), UINT64_MAX);
    platform.GoInMs(3000);
    platform.Process();
    EXPECT_TRUE(platform.mResults.empty());
    platform.mScanError = kErrorNone;
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 100), kErrorNone);
    otPlatRadioEnergyScanDone(FakePlatform::CurrentInstance(), -80);
    platform.GoInMs(1);
    platform.Process();
    EXPECT_EQ(platform.mResults, std::vector<int8_t>({-80}));
}

TEST(RadioSpinelBusLatency, usesInterfaceDefaultUntilExplicitlyOverridden)
{
    static uint32_t sCallbackCount = 0;

    FakeCoprocessorPlatform      platform;
    Spinel::RadioSpinelCallbacks callbacks{};

    sCallbackCount = 0;

    callbacks.mReceiveDone       = [](otInstance *, otRadioFrame *, otError) {};
    callbacks.mTransmitDone      = [](otInstance *, otRadioFrame *, otRadioFrame *, otError) {};
    callbacks.mEnergyScanDone    = [](otInstance *, int8_t) {};
    callbacks.mTxStarted         = [](otInstance *, otRadioFrame *) {};
    callbacks.mBusLatencyChanged = [](otInstance *) { ++sCallbackCount; };
    platform.mRadioSpinel.SetCallbacks(callbacks);

    platform.mSpinelInterface.mBusLatency = 3000;
    EXPECT_EQ(platform.mRadioSpinel.GetBusLatency(), 3000u);

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.GetBusLatency(), 3000u);
    EXPECT_EQ(sCallbackCount, 1u);

    // Setting the same value as the interface default does not fire a redundant callback,
    // while still latching the explicit override if the interface default changes later.
    platform.mRadioSpinel.SetBusLatency(3000);
    EXPECT_EQ(sCallbackCount, 1u);
    platform.mSpinelInterface.mBusLatency = 5000;
    EXPECT_EQ(platform.mRadioSpinel.GetBusLatency(), 3000u);

    // Explicitly overriding to 0 overrides the non-zero SpinelInterface default and notifies.
    platform.mRadioSpinel.SetBusLatency(0);
    EXPECT_EQ(platform.mRadioSpinel.GetBusLatency(), 0u);
    EXPECT_EQ(sCallbackCount, 2u);

    // Explicitly setting a non-zero value updates and notifies again.
    platform.mRadioSpinel.SetBusLatency(4500);
    EXPECT_EQ(platform.mRadioSpinel.GetBusLatency(), 4500u);
    EXPECT_EQ(sCallbackCount, 3u);
}

TEST(RadioSpinelBusLatency, notifiesOnEnableAndWhenUpdatedWhileEnabled)
{
    static std::vector<uint32_t> sObservedLatencies;
    static otInstance           *sObservedInstance = nullptr;

    FakeCoprocessorPlatform      platform;
    Spinel::RadioSpinelCallbacks callbacks{};

    sObservedLatencies.clear();
    sObservedInstance = nullptr;

    callbacks.mReceiveDone       = [](otInstance *, otRadioFrame *, otError) {};
    callbacks.mTransmitDone      = [](otInstance *, otRadioFrame *, otRadioFrame *, otError) {};
    callbacks.mEnergyScanDone    = [](otInstance *, int8_t) {};
    callbacks.mTxStarted         = [](otInstance *, otRadioFrame *) {};
    callbacks.mBusLatencyChanged = [](otInstance *aInstance) {
        auto &plat        = static_cast<FakeCoprocessorPlatform &>(FakePlatform::CurrentPlatform());
        sObservedInstance = aInstance;
        sObservedLatencies.push_back(plat.mRadioSpinel.GetBusLatency());
    };
    platform.mRadioSpinel.SetCallbacks(callbacks);

    platform.mRadioSpinel.SetBusLatency(1500);
    EXPECT_EQ(platform.mRadioSpinel.GetBusLatency(), 1500u);
    EXPECT_TRUE(sObservedLatencies.empty());

    platform.mSpinelInterface.mSendError = kErrorNoBufs;
    EXPECT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorFailed);
    EXPECT_FALSE(platform.mRadioSpinel.IsEnabled());
    EXPECT_TRUE(sObservedLatencies.empty());
    platform.mSpinelInterface.mSendError = kErrorNone;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    EXPECT_EQ(sObservedInstance, FakePlatform::CurrentInstance());
    EXPECT_EQ(sObservedLatencies, std::vector<uint32_t>({1500u}));

    platform.mRadioSpinel.SetBusLatency(1500);
    EXPECT_EQ(sObservedLatencies, std::vector<uint32_t>({1500u}));

    platform.mRadioSpinel.SetBusLatency(3200);
    EXPECT_EQ(sObservedLatencies, std::vector<uint32_t>({1500u, 3200u}));

    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    platform.mRadioSpinel.SetBusLatency(800);
    EXPECT_EQ(sObservedLatencies, std::vector<uint32_t>({1500u, 3200u}));

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    EXPECT_EQ(sObservedLatencies, std::vector<uint32_t>({1500u, 3200u, 800u}));
}

static void RecordSpinelExitHandler(uint8_t aExitCode, void *aContext)
{
    int tag = *static_cast<const int *>(aContext);

    std::fprintf(stderr, "SPINEL_EXIT_HANDLER:code=%u:tag=%d\n", static_cast<unsigned int>(aExitCode), tag);
    std::fflush(stderr);
}

static void ObserveRcpTimestampResponses(FakeCoprocessorPlatform &aPlatform, uint32_t &aCount)
{
    aPlatform.mSpinelInterface.mFrameObserver = [&aCount](const uint8_t *aFrame, uint16_t aLength) {
        uint8_t      header;
        unsigned int command;
        unsigned int key;

        if ((spinel_datatype_unpack(aFrame, aLength, "Cii", &header, &command, &key) > 0) &&
            (command == SPINEL_CMD_PROP_VALUE_IS) && (key == SPINEL_PROP_RCP_TIMESTAMP))
        {
            aCount++;
        }
    };
}

TEST(RadioSpinelTimeSync, recalcStartFollowsTimeSyncState)
{
    FakeCoprocessorPlatform platform;
    Spinel::RadioSpinel    &radioSpinel = platform.mRadioSpinel;
    uint32_t                syncCount   = 0;

    ObserveRcpTimestampResponses(platform, syncCount);

    ASSERT_EQ(radioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    EXPECT_EQ(radioSpinel.GetNextRadioTimeRecalcStart(), UINT64_MAX);
    EXPECT_EQ(radioSpinel.GetNow(), UINT64_MAX);

    // Turning on time sync requests an immediate sync.
    radioSpinel.SetTimeSyncState(true);
    EXPECT_EQ(radioSpinel.GetNextRadioTimeRecalcStart(), 0u);

    radioSpinel.Process(nullptr);
    EXPECT_EQ(syncCount, 1u);
    EXPECT_EQ(radioSpinel.GetNextRadioTimeRecalcStart(),
              platform.GetNow() + OPENTHREAD_SPINEL_CONFIG_RCP_TIME_SYNC_INTERVAL);
    EXPECT_NE(radioSpinel.GetNow(), UINT64_MAX);

    // A redundant call keeps the current recalculation start.
    radioSpinel.SetTimeSyncState(true);
    EXPECT_EQ(radioSpinel.GetNextRadioTimeRecalcStart(),
              platform.GetNow() + OPENTHREAD_SPINEL_CONFIG_RCP_TIME_SYNC_INTERVAL);

    platform.GoInUs(OPENTHREAD_SPINEL_CONFIG_RCP_TIME_SYNC_INTERVAL);
    radioSpinel.Process(nullptr);
    EXPECT_EQ(syncCount, 2u);
    EXPECT_EQ(radioSpinel.GetNextRadioTimeRecalcStart(),
              platform.GetNow() + OPENTHREAD_SPINEL_CONFIG_RCP_TIME_SYNC_INTERVAL);

    // Turning off time sync must not leave a stale recalculation start in the past, which would make the POSIX
    // mainloop poll with a zero timeout. The last offset is kept so the radio time stays available (e.g. for diags).
    radioSpinel.SetTimeSyncState(false);
    EXPECT_EQ(radioSpinel.GetNextRadioTimeRecalcStart(), UINT64_MAX);
    EXPECT_NE(radioSpinel.GetNow(), UINT64_MAX);

    platform.GoInUs(OPENTHREAD_SPINEL_CONFIG_RCP_TIME_SYNC_INTERVAL + 1);
    radioSpinel.Process(nullptr);
    EXPECT_EQ(syncCount, 2u);
    EXPECT_EQ(radioSpinel.GetNextRadioTimeRecalcStart(), UINT64_MAX);
    EXPECT_NE(radioSpinel.GetNow(), UINT64_MAX);

    // Turning time sync back on after the interval has passed re-syncs immediately.
    radioSpinel.SetTimeSyncState(true);
    EXPECT_EQ(radioSpinel.GetNextRadioTimeRecalcStart(), 0u);

    radioSpinel.Process(nullptr);
    EXPECT_EQ(syncCount, 3u);
    EXPECT_EQ(radioSpinel.GetNextRadioTimeRecalcStart(),
              platform.GetNow() + OPENTHREAD_SPINEL_CONFIG_RCP_TIME_SYNC_INTERVAL);
    EXPECT_NE(radioSpinel.GetNow(), UINT64_MAX);
}

#if OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT == 0
static void ReentrantDieSpinelExitHandler(uint8_t aExitCode, void *aContext)
{
    int &callCount = *static_cast<int *>(aContext);

    callCount++;
    std::fprintf(stderr, "SPINEL_REENTRANT_DIE:code=%u:count=%d\n", static_cast<unsigned int>(aExitCode), callCount);
    std::fflush(stderr);

    DieNow(OT_EXIT_INVALID_STATE);
}

TEST(RadioSpinelExitHandler, invokesExitHandlerOnRcpTimeout)
{
    EnergyScanPlatform platform;
    int                tag = 42;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.EnergyScan(18, 3000), kErrorNone);
    platform.GoInMs(3000 + OPENTHREAD_SPINEL_CONFIG_RCP_ENERGY_SCAN_WAIT_TIME_SECS * 1000 - 1);
    platform.Process();

    EXPECT_EXIT(
        {
            otExitSetHandler(RecordSpinelExitHandler, &tag);
            platform.GoInMs(1);
            platform.Process();
        },
        ::testing::ExitedWithCode(OT_EXIT_RADIO_SPINEL_NO_RESPONSE),
        ::testing::HasSubstr("SPINEL_EXIT_HANDLER:code=6:tag=42"));
}

TEST(RadioSpinelExitHandler, invokesExitHandlerOnUnexpectedRcpReset)
{
    EnergyScanPlatform platform;
    uint8_t            frame[16];
    spinel_ssize_t     length;
    int                tag = 42;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    length = spinel_datatype_pack(frame, sizeof(frame), "Ciii", SPINEL_HEADER_FLAG, SPINEL_CMD_PROP_VALUE_IS,
                                  SPINEL_PROP_LAST_STATUS, SPINEL_STATUS_RESET_POWER_ON);
    ASSERT_GT(length, 0);

    EXPECT_EXIT(
        {
            otExitSetHandler(RecordSpinelExitHandler, &tag);
            platform.ReceiveFrame(frame, static_cast<uint16_t>(length));
        },
#if OPENTHREAD_SPINEL_CONFIG_ABORT_ON_UNEXPECTED_RCP_RESET_ENABLE
        ::testing::KilledBySignal(SIGABRT),
#else
        ::testing::ExitedWithCode(OT_EXIT_RADIO_SPINEL_RESET),
#endif
        ::testing::HasSubstr("SPINEL_EXIT_HANDLER:code=4:tag=42"));
}

TEST(RadioSpinelExitHandler, preservesTerminationModeWhenHandlerCallsDieNowOnUnexpectedRcpReset)
{
    EnergyScanPlatform platform;
    uint8_t            frame[16];
    spinel_ssize_t     length;
    int                callCount = 0;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    length = spinel_datatype_pack(frame, sizeof(frame), "Ciii", SPINEL_HEADER_FLAG, SPINEL_CMD_PROP_VALUE_IS,
                                  SPINEL_PROP_LAST_STATUS, SPINEL_STATUS_RESET_POWER_ON);
    ASSERT_GT(length, 0);

    EXPECT_EXIT(
        {
            otExitSetHandler(ReentrantDieSpinelExitHandler, &callCount);
            platform.ReceiveFrame(frame, static_cast<uint16_t>(length));
        },
#if OPENTHREAD_SPINEL_CONFIG_ABORT_ON_UNEXPECTED_RCP_RESET_ENABLE
        ::testing::KilledBySignal(SIGABRT),
#else
        ::testing::ExitedWithCode(OT_EXIT_RADIO_SPINEL_RESET),
#endif
        ::testing::AllOf(::testing::HasSubstr("SPINEL_REENTRANT_DIE:code=4:count=1"),
                         ::testing::Not(::testing::HasSubstr("count=2"))));
}
#endif // OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT == 0

#if OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0
TEST(RadioSpinelExitHandler, invokesExitHandlerWhenRcpRestorationExhausted)
{
    EnergyScanPlatform platform;
    uint8_t            frame[16];
    spinel_ssize_t     length;
    int                tag = 42;

    ASSERT_EQ(platform.mRadioSpinel.Enable(FakePlatform::CurrentInstance()), kErrorNone);
    length = spinel_datatype_pack(frame, sizeof(frame), "Ciii", SPINEL_HEADER_FLAG, SPINEL_CMD_PROP_VALUE_IS,
                                  SPINEL_PROP_LAST_STATUS, SPINEL_STATUS_RESET_POWER_ON);
    ASSERT_GT(length, 0);

    platform.mSpinelInterface.mFrameFilter = [](const uint8_t *aFrame, uint16_t aLength) {
        uint8_t      header;
        unsigned int command;
        unsigned int key;

        if (spinel_datatype_unpack(aFrame, aLength, "Cii", &header, &command, &key) <= 0 ||
            command != SPINEL_CMD_PROP_VALUE_IS)
        {
            return true;
        }

        if (key == SPINEL_PROP_STREAM_LOG || key == SPINEL_PROP_STREAM_DEBUG)
        {
            return false;
        }

        if (SPINEL_HEADER_GET_TID(header) != 0 && key == SPINEL_PROP_PHY_ENABLED)
        {
            return false;
        }

        return true;
    };

    EXPECT_EXIT(
        {
            otExitSetHandler(RecordSpinelExitHandler, &tag);
            platform.ReceiveFrame(frame, static_cast<uint16_t>(length));
        },
        ::testing::ExitedWithCode(OT_EXIT_FAILURE), ::testing::HasSubstr("SPINEL_EXIT_HANDLER:code=1:tag=42"));
}
#endif // OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0

TEST(RadioSpinelExitHandler, invokesExitHandlerOnResetCoprocessorFailure)
{
    FakeCoprocessorPlatform platform;
    spinel_iid_t            iids[]{0};
    int                     tag = 42;

    EXPECT_EXIT(
        {
            otExitSetHandler(RecordSpinelExitHandler, &tag);
            platform.mSpinelInterface.mSendError = kErrorFailed;
            platform.mSpinelDriver.Deinit();
            platform.mSpinelDriver.Init(platform.mSpinelInterface, true, iids, OT_ARRAY_LENGTH(iids));
        },
        ::testing::ExitedWithCode(OT_EXIT_FAILURE), ::testing::HasSubstr("SPINEL_EXIT_HANDLER:code=1:tag=42"));
}

class RadioDisablePlatform : public FakeCoprocessorPlatform
{
public:
    RadioDisablePlatform(void)
        : FakeCoprocessorPlatform(OT_RADIO_CAPS_ALT_SHORT_ADDR | OT_RADIO_CAPS_RX_ON_WHEN_IDLE |
                                      OT_RADIO_CAPS_TRANSMIT_SEC,
                                  /* aSoftwareReset */ true)
    {
        sHostFrameCounter = 0;

        mSpinelInterface.mFrameObserver = [this](const uint8_t *aFrame, uint16_t aLength) {
            uint8_t      header;
            unsigned int command;
            unsigned int key;
            unsigned int status;

            if (spinel_datatype_unpack(aFrame, aLength, "Cii", &header, &command, &key) <= 0 ||
                SPINEL_HEADER_GET_TID(header) == 0)
            {
                return;
            }

            mResponseCount++;
            mResponseCountByKey[key]++;

            if (key == SPINEL_PROP_LAST_STATUS &&
                spinel_datatype_unpack(aFrame, aLength, "Ciii", &header, &command, &key, &status) > 0 &&
                status == SPINEL_STATUS_INVALID_STATE)
            {
                mInvalidStateCount++;
            }
        };
    }

    void ReceiveRcpReset(void)
    {
        uint8_t                 frame[16];
        Spinel::FrameBuffer<64> buffer;
        Hdlc::Encoder           encoder(buffer);
        spinel_ssize_t          length;

        length = spinel_datatype_pack(frame, sizeof(frame), "Ciii", SPINEL_HEADER_FLAG, SPINEL_CMD_PROP_VALUE_IS,
                                      SPINEL_PROP_LAST_STATUS, SPINEL_STATUS_RESET_POWER_ON);
        ASSERT_GT(length, 0);
        ASSERT_EQ(encoder.BeginFrame(), kErrorNone);
        ASSERT_EQ(encoder.Encode(frame, static_cast<uint16_t>(length)), kErrorNone);
        ASSERT_EQ(encoder.EndFrame(), kErrorNone);
        mSpinelInterface.Receive(buffer.GetFrame(), buffer.GetLength());
        mSpinelDriver.Process(nullptr);
        mRadioSpinel.Process(nullptr);
    }

    uint32_t                         mResponseCount     = 0; ///< Number of RCP responses to host commands.
    uint32_t                         mInvalidStateCount = 0; ///< Number of `SPINEL_STATUS_INVALID_STATE` responses.
    std::map<unsigned int, uint32_t> mResponseCountByKey;    ///< Number of RCP responses per property key.
};

TEST(RadioSpinelDisable, shouldDisableRcpPhy)
{
    RadioDisablePlatform platform;
    otInstance          *rcp = FakePlatform::CurrentInstance();

    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);
    EXPECT_TRUE(otLinkRawIsEnabled(rcp));

    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    EXPECT_FALSE(platform.mRadioSpinel.IsEnabled());
    EXPECT_FALSE(otLinkRawIsEnabled(rcp));

    // The RCP rejects MAC properties while its PHY is disabled.
    EXPECT_EQ(platform.mRadioSpinel.Set(SPINEL_PROP_MAC_SRC_MATCH_ENABLED, SPINEL_DATATYPE_BOOL_S, true),
              kErrorInvalidState);
}

TEST(RadioSpinelDisable, shouldCacheMacPropertiesWhileDisabledAndRestoreThemOnEnable)
{
    constexpr uint16_t     kPanId             = 0x1234;
    constexpr uint16_t     kShortAddr         = 0x5678;
    constexpr uint16_t     kAltShortAddr      = 0x4321;
    constexpr uint16_t     kSrcMatchShortAddr = 0x9abc;
    constexpr otExtAddress kExtAddr{0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80};
    constexpr otExtAddress kSrcMatchExtAddr{0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    constexpr otExtAddress kSrcMatchExtAddrReversed{0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};

    RadioDisablePlatform platform;
    otInstance          *rcp = FakePlatform::CurrentInstance();

    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    platform.mResponseCount = 0;

    EXPECT_EQ(platform.mRadioSpinel.SetPanId(kPanId), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.SetShortAddress(kShortAddr), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.SetAlternateShortAddress(kAltShortAddr), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.SetExtendedAddress(kExtAddr), kErrorNone);
#if !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    {
        otMacKeyMaterial key{};

        memset(key.mKeyMaterial.mKey.m8, 0xa5, sizeof(key.mKeyMaterial.mKey.m8));
        EXPECT_EQ(platform.mRadioSpinel.SetMacKey(Mac::Frame::kKeyIdMode1, 1, &key, &key, &key), kErrorNone);
    }
#endif
    EXPECT_EQ(platform.mRadioSpinel.SetMacFrameCounter(100, /* aSetIfLarger */ false), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.SetRxOnWhenIdle(false), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.SetPromiscuous(true), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.EnableSrcMatch(true), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.AddSrcMatchShortEntry(kSrcMatchShortAddr), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.AddSrcMatchExtEntry(kSrcMatchExtAddr), kErrorNone);
    EXPECT_EQ(platform.mRadioSpinel.ClearSrcMatchShortEntry(kShortAddr), kErrorNoAddress);

    // Nothing is sent to the RCP while disabled.
    EXPECT_EQ(platform.mResponseCount, 0u);
    EXPECT_NE(otLinkGetPanId(rcp), kPanId);
    EXPECT_NE(platform.GetAlternateShortAddress(), kAltShortAddr);
    EXPECT_TRUE(platform.GetRxOnWhenIdle());
    EXPECT_FALSE(platform.SrcMatchHasShortEntry(kSrcMatchShortAddr));

    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);

    EXPECT_EQ(platform.mInvalidStateCount, 0u);
    EXPECT_EQ(platform.GetAlternateShortAddress(), kAltShortAddr);
    EXPECT_FALSE(platform.GetRxOnWhenIdle());
    EXPECT_EQ(otLinkGetPanId(rcp), kPanId);
    EXPECT_EQ(otLinkGetShortAddress(rcp), kShortAddr);
    EXPECT_EQ(memcmp(otLinkGetExtendedAddress(rcp), &kExtAddr, sizeof(kExtAddr)), 0);
    EXPECT_TRUE(platform.SrcMatchIsEnabled());
    EXPECT_TRUE(platform.SrcMatchHasShortEntry(kSrcMatchShortAddr));
    EXPECT_TRUE(platform.SrcMatchHasExtEntry(kSrcMatchExtAddrReversed));
}

#if OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0
TEST(RadioSpinelDisable, shouldKeepRcpPhyDisabledAfterRcpRecoveryWhileDisabled)
{
    constexpr uint16_t kPanId = 0x1234;

    RadioDisablePlatform platform;
    otInstance          *rcp             = FakePlatform::CurrentInstance();
    bool                 droppedResponse = false;

    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);

    // Makes the restoration read the frame counter of the instance.
    ASSERT_EQ(platform.mRadioSpinel.SetMacFrameCounter(100, /* aSetIfLarger */ false), kErrorNone);

    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetPanId(kPanId), kErrorNone);

    // Drop the response to a property allowed while disabled, so the RCP times
    // out and is recovered while the radio is disabled.
    platform.mSpinelInterface.mFrameFilter = [&](const uint8_t *aFrame, uint16_t aLength) {
        uint8_t      header;
        unsigned int command;
        unsigned int key;

        if (!droppedResponse && spinel_datatype_unpack(aFrame, aLength, "Cii", &header, &command, &key) > 0 &&
            SPINEL_HEADER_GET_TID(header) != 0 && key == SPINEL_PROP_PHY_CHAN_SUPPORTED)
        {
            droppedResponse = true;
            return false;
        }

        return true;
    };

    EXPECT_NE(platform.mRadioSpinel.GetRadioChannelMask(/* aPreferred */ false), 0u);
    EXPECT_TRUE(droppedResponse);
    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 1u);

    // The MAC properties are restored, but the RCP PHY ends up disabled again.
    EXPECT_FALSE(platform.mRadioSpinel.IsEnabled());
    EXPECT_FALSE(otLinkRawIsEnabled(rcp));
    EXPECT_EQ(otLinkGetPanId(rcp), kPanId);
    EXPECT_EQ(platform.mInvalidStateCount, 0u);

    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);
    EXPECT_TRUE(otLinkRawIsEnabled(rcp));
    EXPECT_EQ(platform.mInvalidStateCount, 0u);
}

TEST(RadioSpinelDisable, shouldRestoreAllPropertiesOnEnableAfterRcpResetWhileDisabled)
{
    constexpr int8_t   kCcaThreshold = -70;
    constexpr uint16_t kPanId        = 0x1234;

    RadioDisablePlatform platform;
    otInstance          *rcp = FakePlatform::CurrentInstance();

    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetCcaEnergyDetectThreshold(kCcaThreshold), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetPanId(kPanId), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);

    platform.ReceiveRcpReset();

    EXPECT_EQ(platform.mRadioSpinel.GetRadioSpinelMetrics().mRcpRestorationCount, 0u);
    EXPECT_FALSE(otLinkRawIsEnabled(rcp));

    platform.mResponseCountByKey.clear();
    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);

    EXPECT_EQ(platform.mResponseCountByKey[SPINEL_PROP_PHY_CCA_THRESHOLD], 1u);
    EXPECT_EQ(platform.mResponseCountByKey[SPINEL_PROP_MAC_15_4_PANID], 1u);
    EXPECT_EQ(otLinkGetPanId(rcp), kPanId);
    EXPECT_EQ(platform.mInvalidStateCount, 0u);

    // Later enables only restore the MAC properties.
    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    platform.mResponseCountByKey.clear();
    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);

    EXPECT_EQ(platform.mResponseCountByKey[SPINEL_PROP_PHY_CCA_THRESHOLD], 0u);
    EXPECT_EQ(platform.mResponseCountByKey[SPINEL_PROP_MAC_15_4_PANID], 1u);
}
#endif // OPENTHREAD_SPINEL_CONFIG_RCP_RESTORATION_MAX_COUNT > 0

TEST(RadioSpinelDisable, shouldOnlyRestoreMacPropertiesOnEnableWithoutRcpReset)
{
    RadioDisablePlatform platform;
    otInstance          *rcp = FakePlatform::CurrentInstance();

    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetCcaEnergyDetectThreshold(-70), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);

    platform.mResponseCountByKey.clear();
    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);

    EXPECT_EQ(platform.mResponseCountByKey[SPINEL_PROP_PHY_CCA_THRESHOLD], 0u);
    EXPECT_EQ(platform.mResponseCountByKey[SPINEL_PROP_MAC_15_4_PANID], 1u);
}

#if !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
TEST(RadioSpinelDisable, shouldOnlyRestoreMacKeyAndFrameCounterSetWhileDisabled)
{
    RadioDisablePlatform platform;
    otInstance          *rcp = FakePlatform::CurrentInstance();
    otMacKeyMaterial     key{};

    memset(key.mKeyMaterial.mKey.m8, 0xa5, sizeof(key.mKeyMaterial.mKey.m8));

    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetMacKey(Mac::Frame::kKeyIdMode1, 1, &key, &key, &key), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetMacFrameCounter(100, /* aSetIfLarger */ false), kErrorNone);
    sHostFrameCounter = 100;
    EXPECT_EQ(platform.GetMacKeySetCount(), 1u);
    EXPECT_EQ(platform.GetMacFrameCounter(), 100u);

    // The RCP retains the MAC key and frame counter, so nothing set before disabling is sent again.
    platform.SetMacFrameCounter(150);
    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);
    EXPECT_EQ(platform.GetMacKeySetCount(), 1u);
    EXPECT_EQ(platform.GetMacFrameCounter(), 150u);

    // Setting the MAC key resets the frame counter of this radio, so the frame counter follows the key.
    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetMacKey(Mac::Frame::kKeyIdMode1, 2, &key, &key, &key), kErrorNone);
    EXPECT_EQ(platform.GetMacKeySetCount(), 1u);
    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);
    EXPECT_EQ(platform.GetMacKeySetCount(), 2u);
    EXPECT_EQ(platform.GetMacFrameCounter(), 100u);

    // A frame counter set-if-larger while disabled never moves the RCP frame counter backwards.
    platform.SetMacFrameCounter(200);
    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetMacFrameCounter(120, /* aSetIfLarger */ true), kErrorNone);
    sHostFrameCounter = 120;
    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);
    EXPECT_EQ(platform.GetMacFrameCounter(), 200u);

    // A frame counter set while disabled overwrites the RCP frame counter, even if followed by a
    // set-if-larger.
    ASSERT_EQ(platform.mRadioSpinel.Disable(), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetMacFrameCounter(0, /* aSetIfLarger */ false), kErrorNone);
    ASSERT_EQ(platform.mRadioSpinel.SetMacFrameCounter(5, /* aSetIfLarger */ true), kErrorNone);
    sHostFrameCounter = 5;
    ASSERT_EQ(platform.mRadioSpinel.Enable(rcp), kErrorNone);
    EXPECT_EQ(platform.GetMacKeySetCount(), 2u);
    EXPECT_EQ(platform.GetMacFrameCounter(), 5u);
    EXPECT_EQ(platform.mInvalidStateCount, 0u);
}
#endif // !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
