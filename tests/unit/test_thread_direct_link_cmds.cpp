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

#include <openthread/config.h>

#include "test_platform.h"
#include "test_util.hpp"

#include "common/bit_utils.hpp"
#include "common/code_utils.hpp"
#include "common/encoding.hpp"
#include "thread_direct/td_commands.hpp"

namespace ot {
namespace ThreadDirect {

#if OT_CONFIG_THREAD_DIRECT_ENABLE

static constexpr uint8_t kThreadMacCmdId       = 0x34;
static constexpr uint8_t kLinkRequestSubCmdId  = 0x02;
static constexpr uint8_t kLinkResponseSubCmdId = 0x03;
static constexpr uint8_t kLinkAcceptSubCmdId   = 0x04;
static constexpr uint8_t kLinkUpdateSubCmdId   = 0x05;

static constexpr uint8_t kReqFlagRam           = (1 << 7);
static constexpr uint8_t kReqFlagClockAccuracy = (1 << 6);
static constexpr uint8_t kReqFlagChannel       = (1 << 5);

static constexpr uint8_t kRespFlagRam                 = (1 << 7);
static constexpr uint8_t kRespFlagSlw                 = (1 << 6);
static constexpr uint8_t kRespFlagClockAccuracy       = (1 << 5);
static constexpr uint8_t kRespFlagSupervisionInterval = (1 << 4);

static constexpr uint8_t kAcceptFlagSlw                 = (1 << 7);
static constexpr uint8_t kAcceptFlagSupervisionInterval = (1 << 6);

static constexpr uint8_t kUpdateFlagRam                 = (1 << 7);
static constexpr uint8_t kUpdateFlagSlw                 = (1 << 6);
static constexpr uint8_t kUpdateFlagClockAccuracy       = (1 << 5);
static constexpr uint8_t kUpdateFlagSupervisionInterval = (1 << 4);
static constexpr uint8_t kUpdateFlagChannel             = (1 << 3);

static constexpr uint16_t kMaxLinkCmdBufSize = 64;

static constexpr Radio::Time64 kDefaultFrameTimestamp = 500000;

static void VerifyRadioAvailabilityMatches(const RadioAvailability &aActual, const RadioAvailability &aExpected)
{
    VerifyOrQuit(aActual.IsSpecified() == aExpected.IsSpecified());

    if (aExpected.IsSpecified())
    {
        uint8_t byteLen = BytesForBitSize(aExpected.GetBitLength());

        VerifyOrQuit(aActual.GetStartTime() == aExpected.GetStartTime());
        VerifyOrQuit(aActual.GetSlotDuration() == aExpected.GetSlotDuration());
        VerifyOrQuit(aActual.GetBitLength() == aExpected.GetBitLength());
        VerifyOrQuit(memcmp(aActual.GetBitmap(), aExpected.GetBitmap(), byteLen) == 0);
        VerifyOrQuit(aActual.Compare(aExpected) == RadioAvailability::kMatch);
    }
}

static void VerifyListenScheduleMatches(const ListenSchedule &aActual, const ListenSchedule &aExpected)
{
    VerifyOrQuit(aActual.IsSpecified() == aExpected.IsSpecified());

    if (aExpected.IsSpecified())
    {
        VerifyOrQuit(aActual.GetStartTime() == aExpected.GetStartTime());
        VerifyOrQuit(aActual.GetPeriod() == aExpected.GetPeriod());
        VerifyOrQuit(aActual.GetPhase() == aExpected.GetPhase());
        VerifyOrQuit(aActual.GetMinDuration() == aExpected.GetMinDuration());
        VerifyOrQuit(aActual.GetExtendedDuration() == aExpected.GetExtendedDuration());
    }
}

static void VerifyClockAccuracyMatches(const Mac::CslAccuracy &aActual, const Mac::CslAccuracy &aExpected)
{
    VerifyOrQuit(aActual.GetClockAccuracy() == aExpected.GetClockAccuracy());
    VerifyOrQuit(aActual.GetUncertainty() == aExpected.GetUncertainty());
}

static void VerifySlotDefAndRamSlwBytes(FrameData               &aData,
                                        Radio::Time64            aFrameTimestamp,
                                        const RadioAvailability *aRam,
                                        const ListenSchedule    *aSlw)
{
    uint16_t        slotDef;
    const SlotGrid *slotGrid = nullptr;

    if ((aRam == nullptr) && (aSlw == nullptr))
    {
        ExitNow();
    }

    slotGrid = (aRam != nullptr) ? static_cast<const SlotGrid *>(aRam) : static_cast<const SlotGrid *>(aSlw);

    SuccessOrQuit(aData.ReadUint<kBigEndian>(slotDef));

    {
        uint16_t expectedOffset = static_cast<uint16_t>(slotGrid->GetStartTime() - aFrameTimestamp);

        VerifyOrQuit(((slotDef >> 14) & 0x3) == 0);
        VerifyOrQuit((slotDef & 0x3fff) == expectedOffset);
    }

    if (aRam != nullptr)
    {
        uint8_t headerByte;
        uint8_t bitLength;
        uint8_t byteLength;

        VerifyOrQuit(aRam->IsSpecified());

        SuccessOrQuit(aData.ReadUint8(headerByte));
        VerifyOrQuit(((headerByte >> 7) & 0x1) == static_cast<uint8_t>(aRam->GetSlotDuration()));
        bitLength = headerByte & 0x7f;
        VerifyOrQuit(bitLength == aRam->GetBitLength());

        byteLength = BytesForBitSize(bitLength);
        VerifyOrQuit(aData.CanRead(byteLength));
        VerifyOrQuit(memcmp(aData.GetBytes(), aRam->GetBitmap(), byteLength) == 0);
        aData.SkipOver(byteLength);
    }

    if (aSlw != nullptr)
    {
        uint16_t period;
        uint16_t phase;
        uint8_t  durByte;

        VerifyOrQuit(aSlw->IsSpecified());

        SuccessOrQuit(aData.ReadUint<kBigEndian>(period));
        SuccessOrQuit(aData.ReadUint<kBigEndian>(phase));
        SuccessOrQuit(aData.ReadUint8(durByte));

        VerifyOrQuit(period == aSlw->GetPeriod());
        VerifyOrQuit(phase == aSlw->GetPhase());
        VerifyOrQuit(((durByte >> 4) & 0x0f) == (aSlw->GetMinDuration() - 1));
        VerifyOrQuit((durByte & 0x0f) == aSlw->GetExtendedDuration());
    }

exit:
    return;
}

template <typename CommandInfoType>
static void VerifyPrepareBufferFailures(CommandInfoType &aInfo, Radio::Time64 aFrameTimestamp)
{
    static const uint8_t kPrefixBytes[] = {0xde, 0xad};

    uint8_t      fullBuffer[kMaxLinkCmdBufSize];
    FrameBuilder fullBuilder;
    uint16_t     requiredLength;

    fullBuilder.Init(fullBuffer, sizeof(fullBuffer));
    SuccessOrQuit(aInfo.PrepareIn(fullBuilder, aFrameTimestamp));
    requiredLength = fullBuilder.GetLength();

    for (uint16_t maxLen = 0; maxLen < requiredLength; maxLen++)
    {
        uint8_t      smallBuffer[kMaxLinkCmdBufSize];
        FrameBuilder smallBuilder;

        smallBuilder.Init(smallBuffer, maxLen);
        VerifyOrQuit(aInfo.PrepareIn(smallBuilder, aFrameTimestamp) == kErrorNoBufs);
    }

    // Exact capacity succeeds.
    {
        uint8_t      exactBuffer[kMaxLinkCmdBufSize];
        FrameBuilder exactBuilder;

        exactBuilder.Init(exactBuffer, requiredLength);
        SuccessOrQuit(aInfo.PrepareIn(exactBuilder, aFrameTimestamp));
        VerifyOrQuit(exactBuilder.GetLength() == requiredLength);
        VerifyOrQuit(exactBuilder.GetRemainingLength() == 0);
        VerifyOrQuit(memcmp(exactBuilder.GetBytes(), fullBuilder.GetBytes(), requiredLength) == 0);
    }

    // Non-empty `FrameBuilder` with prefix bytes.
    {
        uint8_t      prefixedBuffer[kMaxLinkCmdBufSize];
        FrameBuilder prefixedBuilder;

        prefixedBuilder.Init(prefixedBuffer, static_cast<uint16_t>(sizeof(kPrefixBytes) + requiredLength - 1));
        SuccessOrQuit(prefixedBuilder.AppendBytes(kPrefixBytes, sizeof(kPrefixBytes)));
        VerifyOrQuit(aInfo.PrepareIn(prefixedBuilder, aFrameTimestamp) == kErrorNoBufs);

        prefixedBuilder.Init(prefixedBuffer, static_cast<uint16_t>(sizeof(kPrefixBytes) + requiredLength));
        SuccessOrQuit(prefixedBuilder.AppendBytes(kPrefixBytes, sizeof(kPrefixBytes)));
        SuccessOrQuit(aInfo.PrepareIn(prefixedBuilder, aFrameTimestamp));
        VerifyOrQuit(prefixedBuilder.GetRemainingLength() == 0);
        VerifyOrQuit(memcmp(prefixedBuilder.GetBytes(), kPrefixBytes, sizeof(kPrefixBytes)) == 0);
        VerifyOrQuit(
            memcmp(prefixedBuilder.GetBytes() + sizeof(kPrefixBytes), fullBuilder.GetBytes(), requiredLength) == 0);
    }
}

template <typename CommandInfoType>
static void VerifyHeaderAndTruncationFailures(uint8_t        aExpectedSubCmdId,
                                              uint16_t       aMinHeaderLen,
                                              const uint8_t *aFullFrame,
                                              uint16_t       aFullLen,
                                              uint8_t        aUnknownFlagsMask,
                                              Radio::Time64  aFrameTimestamp)
{
    static const uint8_t kInvalidCmdIds[] = {0x00, 0x04, 0x07, 0x33, 0x35, 0xff};
    static const uint8_t kSubCmdIds[]     = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0xff};

    // Empty and truncated header/required fields (`0 .. aMinHeaderLen - 1`).
    {
        CommandInfoType info;
        FrameData       data;

        data.Init(nullptr, 0);
        VerifyOrQuit(info.ParseFrom(data, aFrameTimestamp) == kErrorParse);

        for (uint16_t len = 0; len < aMinHeaderLen; len++)
        {
            data.Init(aFullFrame, len);
            VerifyOrQuit(info.ParseFrom(data, aFrameTimestamp) == kErrorParse);
        }
    }

    // Wrong MAC Command ID.
    for (uint8_t badCmdId : kInvalidCmdIds)
    {
        uint8_t         frame[kMaxLinkCmdBufSize];
        CommandInfoType info;
        FrameData       data;

        memcpy(frame, aFullFrame, aFullLen);
        frame[0] = badCmdId;
        data.Init(frame, aFullLen);
        VerifyOrQuit(info.ParseFrom(data, aFrameTimestamp) == kErrorParse);
    }

    // Wrong Sub-Command ID.
    for (uint8_t subCmdId : kSubCmdIds)
    {
        uint8_t         frame[kMaxLinkCmdBufSize];
        CommandInfoType info;
        FrameData       data;

        if (subCmdId == aExpectedSubCmdId)
        {
            continue;
        }

        memcpy(frame, aFullFrame, aFullLen);
        frame[1] = subCmdId;
        data.Init(frame, aFullLen);
        VerifyOrQuit(info.ParseFrom(data, aFrameTimestamp) == kErrorParse);
    }

    // Truncated parameter bytes (`aMinHeaderLen + 1 .. aFullLen - 1`), both without and with unknown flag bits.
    if (aFullLen > aMinHeaderLen + 1)
    {
        uint8_t frameWithUnknown[kMaxLinkCmdBufSize];

        memcpy(frameWithUnknown, aFullFrame, aFullLen);
        frameWithUnknown[aMinHeaderLen] |= aUnknownFlagsMask;

        for (uint16_t truncLen = aMinHeaderLen + 1; truncLen < aFullLen; truncLen++)
        {
            CommandInfoType info;
            FrameData       data;

            data.Init(aFullFrame, truncLen);
            VerifyOrQuit(info.ParseFrom(data, aFrameTimestamp) == kErrorParse);

            data.Init(frameWithUnknown, truncLen);
            VerifyOrQuit(info.ParseFrom(data, aFrameTimestamp) == kErrorParse);
        }
    }
}

//---------------------------------------------------------------------------------------------------------------------
// LinkRequestCommand Tests

static void PopulateDirtyLinkRequest(LinkRequestCommand::Info &aInfo)
{
    static const uint8_t kBitmap[] = {0xaa};

    aInfo.mHasRam             = true;
    aInfo.mHasClockAccuracy   = true;
    aInfo.mHasChannel         = true;
    aInfo.mChannel            = Radio::kChannelMin;
    aInfo.mEchoedFrameCounter = 0xdeadbeef;
    SuccessOrQuit(aInfo.mRadioAvailability.Init(1234, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
    aInfo.mClockAccuracy.SetClockAccuracy(99);
    aInfo.mClockAccuracy.SetUncertainty(88);
}

static void VerifyLinkRequestMatches(const LinkRequestCommand::Info &aActual, const LinkRequestCommand::Info &aExpected)
{
    VerifyOrQuit(aActual.mEchoedFrameCounter == aExpected.mEchoedFrameCounter);
    VerifyOrQuit(aActual.mHasRam == aExpected.mHasRam);
    VerifyOrQuit(aActual.mHasClockAccuracy == aExpected.mHasClockAccuracy);
    VerifyOrQuit(aActual.mHasChannel == aExpected.mHasChannel);

    if (aExpected.mHasRam)
    {
        VerifyRadioAvailabilityMatches(aActual.mRadioAvailability, aExpected.mRadioAvailability);
    }

    if (aExpected.mHasClockAccuracy)
    {
        VerifyClockAccuracyMatches(aActual.mClockAccuracy, aExpected.mClockAccuracy);
    }

    if (aExpected.mHasChannel)
    {
        VerifyOrQuit(aActual.mChannel == aExpected.mChannel);
    }
}

static void VerifyLinkRequestEncodedBytes(const FrameBuilder             &aBuilder,
                                          const LinkRequestCommand::Info &aInfo,
                                          Radio::Time64                   aFrameTimestamp)
{
    FrameData data;
    uint8_t   byte;
    uint32_t  fc;
    uint8_t   expectedFlags;

    data.Init(aBuilder.GetBytes(), aBuilder.GetLength());

    SuccessOrQuit(data.ReadUint8(byte));
    VerifyOrQuit(byte == kThreadMacCmdId);

    SuccessOrQuit(data.ReadUint8(byte));
    VerifyOrQuit(byte == kLinkRequestSubCmdId);

    SuccessOrQuit(data.ReadUint<kBigEndian>(fc));
    VerifyOrQuit(fc == aInfo.mEchoedFrameCounter);

    expectedFlags = 0;
    expectedFlags |= aInfo.mHasRam ? kReqFlagRam : 0;
    expectedFlags |= aInfo.mHasClockAccuracy ? kReqFlagClockAccuracy : 0;
    expectedFlags |= aInfo.mHasChannel ? kReqFlagChannel : 0;

    if (expectedFlags != 0)
    {
        SuccessOrQuit(data.ReadUint8(byte));
        VerifyOrQuit(byte == expectedFlags);

        if (aInfo.mHasRam)
        {
            VerifySlotDefAndRamSlwBytes(data, aFrameTimestamp, &aInfo.mRadioAvailability, nullptr);
        }

        if (aInfo.mHasClockAccuracy)
        {
            SuccessOrQuit(data.ReadUint8(byte));
            VerifyOrQuit(byte == aInfo.mClockAccuracy.GetClockAccuracy());
            SuccessOrQuit(data.ReadUint8(byte));
            VerifyOrQuit(byte == aInfo.mClockAccuracy.GetUncertainty());
        }

        if (aInfo.mHasChannel)
        {
            SuccessOrQuit(data.ReadUint8(byte));
            VerifyOrQuit(byte == aInfo.mChannel);
        }
    }

    VerifyOrQuit(data.GetLength() == 0);
}

void TestLinkRequestCommand(void)
{
    static const uint8_t                         kBitmap5[]  = {0b10110000};
    static const uint8_t                         kBitmap13[] = {0xa5, 0xc8};
    static const RadioAvailability::SlotDuration kSlotDurs[] = {RadioAvailability::kSlotDuration625Usec,
                                                                RadioAvailability::kSlotDuration1250Usec};

    // Test all 8 combinations of (mHasRam, mHasClockAccuracy, mHasChannel) across both slot durations.
    for (RadioAvailability::SlotDuration slotDur : kSlotDurs)
    {
        uint32_t slotDurUs = RadioAvailability::SlotDurationToUsec(slotDur);

        for (uint8_t mask = 0; mask < 8; mask++)
        {
            LinkRequestCommand::Info info;
            LinkRequestCommand::Info parsed;
            FrameBuilder             builder;
            FrameData                frameData;
            uint8_t                  buffer[kMaxLinkCmdBufSize];

            info.Clear();
            info.mEchoedFrameCounter = 0x01020304 + mask;

            if (mask & 1)
            {
                info.mHasRam = true;
                // Start time earlier than frame timestamp to verify `RebaseStartTime()`.
                SuccessOrQuit(
                    info.mRadioAvailability.Init(kDefaultFrameTimestamp - 3 * slotDurUs - 100, slotDur, 13, kBitmap13));
            }

            if (mask & 2)
            {
                info.mHasClockAccuracy = true;
                info.mClockAccuracy.SetClockAccuracy(20 + mask);
                info.mClockAccuracy.SetUncertainty(5 + mask);
            }

            if (mask & 4)
            {
                info.mHasChannel = true;
                info.mChannel    = Radio::kChannelMin + mask;
            }

            VerifyOrQuit(info.IsValid());

            memset(buffer, 0xff, sizeof(buffer));
            builder.Init(buffer, sizeof(buffer));
            SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
            VerifyLinkRequestEncodedBytes(builder, info, kDefaultFrameTimestamp);

            frameData.Init(builder.GetBytes(), builder.GetLength());
            PopulateDirtyLinkRequest(parsed);
            SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
            VerifyOrQuit(parsed.IsValid());
            VerifyLinkRequestMatches(parsed, info);

            VerifyPrepareBufferFailures(info, kDefaultFrameTimestamp);
            VerifyHeaderAndTruncationFailures<LinkRequestCommand::Info>(
                kLinkRequestSubCmdId, 6, builder.GetBytes(), builder.GetLength(), 0x1f, kDefaultFrameTimestamp);
        }
    }

    // `mHasRam` with unspecified RAM (`bitLength = 0`) and max bitmap length.
    {
        static const uint8_t kZeroRamLength[] = {
            kThreadMacCmdId, kLinkRequestSubCmdId, 0x11, 0x22, 0x33, 0x44, kReqFlagRam, 0x00, 0x00, 0x00,
        };
        static const uint8_t kZeroRamLength1250[] = {
            kThreadMacCmdId, kLinkRequestSubCmdId, 0x11, 0x22, 0x33, 0x44, kReqFlagRam, 0x00, 0x00, 0x80,
        };

        LinkRequestCommand::Info info;
        LinkRequestCommand::Info parsed;
        FrameBuilder             builder;
        FrameData                frameData;
        uint8_t                  buffer[kMaxLinkCmdBufSize];
        uint8_t                  maxBitmap[RadioAvailability::kMaxBitmapSize];

        // Unspecified RAM (`mHasRam = true`, `IsSpecified() = false`) fails `IsValid()` and `PrepareIn()`.
        info.Clear();
        info.mEchoedFrameCounter = 0x11223344;
        info.mHasRam             = true;
        VerifyOrQuit(!info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        VerifyOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp) == kErrorInvalidArgs);

        // Wire RAM with `bitLength = 0` must fail `ParseFrom()` with `kErrorParse`.
        frameData.Init(kZeroRamLength, sizeof(kZeroRamLength));
        VerifyOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp) == kErrorParse);

        frameData.Init(kZeroRamLength1250, sizeof(kZeroRamLength1250));
        VerifyOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp) == kErrorParse);

        // Max bitmap length RAM with non-byte-aligned 5-bit RAM test as well.
        memset(maxBitmap, 0x5a, sizeof(maxBitmap));
        info.Clear();
        info.mEchoedFrameCounter = 0x55667788;
        info.mHasRam             = true;
        SuccessOrQuit(info.mRadioAvailability.Init(kDefaultFrameTimestamp + 250,
                                                   RadioAvailability::kSlotDuration625Usec,
                                                   RadioAvailability::kMaxBitmapLength, maxBitmap));

        builder.Init(buffer, sizeof(buffer));
        SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
        VerifyLinkRequestEncodedBytes(builder, info, kDefaultFrameTimestamp);

        frameData.Init(builder.GetBytes(), builder.GetLength());
        PopulateDirtyLinkRequest(parsed);
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyLinkRequestMatches(parsed, info);

        // 5-bit RAM.
        info.Clear();
        info.mEchoedFrameCounter = 0xaabbccdd;
        info.mHasRam             = true;
        SuccessOrQuit(info.mRadioAvailability.Init(kDefaultFrameTimestamp + 100,
                                                   RadioAvailability::kSlotDuration1250Usec, 5, kBitmap5));

        builder.Init(buffer, sizeof(buffer));
        SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
        VerifyLinkRequestEncodedBytes(builder, info, kDefaultFrameTimestamp);

        frameData.Init(builder.GetBytes(), builder.GetLength());
        PopulateDirtyLinkRequest(parsed);
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyLinkRequestMatches(parsed, info);
    }

    // `IsValid()` checks for channel validity.
    {
        static const uint8_t kBadChannels[] = {0, Radio::kChannelMin - 1, Radio::kChannelMax + 1, 255};

        LinkRequestCommand::Info info;

        // Invalid channel ignored when `!mHasChannel`.
        info.Clear();
        info.mChannel = 0;
        VerifyOrQuit(info.IsValid());

        for (uint8_t badCh : kBadChannels)
        {
            LinkRequestCommand::Info parsed;
            FrameBuilder             builder;
            FrameData                frameData;
            uint8_t                  buffer[kMaxLinkCmdBufSize];

            info.Clear();
            info.mEchoedFrameCounter = 0x12345678;
            info.mHasChannel         = true;
            info.mChannel            = badCh;
            VerifyOrQuit(!info.IsValid());

            // Still encodes and parses as-is.
            builder.Init(buffer, sizeof(buffer));
            SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
            frameData.Init(builder.GetBytes(), builder.GetLength());
            SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
            VerifyOrQuit(!parsed.IsValid());
            VerifyLinkRequestMatches(parsed, info);
        }
    }

    // Forward compatibility: explicit 0x00 flags byte, unknown flag bits with trailing bytes.
    {
        static const uint8_t kExplicitZeroFlags[] = {
            kThreadMacCmdId, kLinkRequestSubCmdId, 0x01, 0x02, 0x03, 0x04, 0x00};
        static const uint8_t kUnknownFlagsWithTrailing[] = {
            kThreadMacCmdId,
            kLinkRequestSubCmdId,
            0xaa,
            0xbb,
            0xcc,
            0xdd,
            static_cast<uint8_t>(kReqFlagChannel | 0x1f),
            Radio::kChannelMax,
            0xde,
            0xad,
            0xbe,
        };

        LinkRequestCommand::Info parsed;
        LinkRequestCommand::Info expected;
        FrameData                frameData;

        expected.Clear();
        expected.mEchoedFrameCounter = 0x01020304;
        PopulateDirtyLinkRequest(parsed);
        frameData.Init(kExplicitZeroFlags, sizeof(kExplicitZeroFlags));
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.IsValid());
        VerifyLinkRequestMatches(parsed, expected);

        expected.Clear();
        expected.mEchoedFrameCounter = 0xaabbccdd;
        expected.mHasChannel         = true;
        expected.mChannel            = Radio::kChannelMax;
        PopulateDirtyLinkRequest(parsed);
        frameData.Init(kUnknownFlagsWithTrailing, sizeof(kUnknownFlagsWithTrailing));
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.IsValid());
        VerifyLinkRequestMatches(parsed, expected);
    }

    // Non-zero reserved SlotDefinition bits, out-of-range SlotOffset (>= 10000), and oversized RAM bitLength (for
    // 625 us and 1250 us) must fail with `kErrorParse`; max valid SlotOffset (9999) must succeed.
    {
        static const uint8_t kReserved01SlotDef[] = {
            kThreadMacCmdId, kLinkRequestSubCmdId, 0, 0, 0, 1, kReqFlagRam, 0x40, 0x05, 0x08, 0xff,
        };
        static const uint8_t kReserved10SlotDef[] = {
            kThreadMacCmdId, kLinkRequestSubCmdId, 0, 0, 0, 1, kReqFlagRam, 0x80, 0x05, 0x08, 0xff,
        };
        static const uint8_t kReserved11SlotDef[] = {
            kThreadMacCmdId, kLinkRequestSubCmdId, 0, 0, 0, 1, kReqFlagRam, 0xc0, 0x05, 0x08, 0xff,
        };
        static const uint8_t kMaxValidOffsetSlotDef[] = {
            kThreadMacCmdId, kLinkRequestSubCmdId, 0, 0, 0, 1, kReqFlagRam, 0x27, 0x0f, 0x08, 0xff,
        };
        static const uint8_t kOutOfRangeOffsetSlotDef[] = {
            kThreadMacCmdId, kLinkRequestSubCmdId, 0, 0, 0, 1, kReqFlagRam, 0x27, 0x10, 0x08, 0xff,
        };

        LinkRequestCommand::Info info;
        FrameData                data;
        uint8_t                  oversizedRamFrame[kMaxLinkCmdBufSize];
        uint8_t                  dummyBitmap[RadioAvailability::kMaxBitmapSize + 1];
        FrameBuilder             builder;

        data.Init(kReserved01SlotDef, sizeof(kReserved01SlotDef));
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);

        data.Init(kReserved10SlotDef, sizeof(kReserved10SlotDef));
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);

        data.Init(kReserved11SlotDef, sizeof(kReserved11SlotDef));
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);

        data.Init(kOutOfRangeOffsetSlotDef, sizeof(kOutOfRangeOffsetSlotDef));
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);

        data.Init(kMaxValidOffsetSlotDef, sizeof(kMaxValidOffsetSlotDef));
        SuccessOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp));
        VerifyOrQuit(info.mHasRam);
        VerifyOrQuit(info.mRadioAvailability.GetStartTime() == kDefaultFrameTimestamp + 9999);
        VerifyOrQuit(info.mRadioAvailability.GetSlotDuration() == RadioAvailability::kSlotDuration625Usec);
        VerifyOrQuit(info.mRadioAvailability.GetBitLength() == 8);

        // Oversized RAM `bitLength` (`kMaxBitmapLength + 1` for 625 us) must fail with `kErrorParse`.
        ClearAllBytes(dummyBitmap);
        builder.Init(oversizedRamFrame, sizeof(oversizedRamFrame));
        SuccessOrQuit(builder.AppendUint8(kThreadMacCmdId));
        SuccessOrQuit(builder.AppendUint8(kLinkRequestSubCmdId));
        SuccessOrQuit(builder.AppendUint<kBigEndian>(static_cast<uint32_t>(1)));
        SuccessOrQuit(builder.AppendUint8(kReqFlagRam));
        SuccessOrQuit(builder.AppendUint<kBigEndian>(static_cast<uint16_t>(0)));
        SuccessOrQuit(builder.AppendUint8(RadioAvailability::kMaxBitmapLength + 1));
        SuccessOrQuit(
            builder.AppendBytes(dummyBitmap, BytesForBitSize<uint16_t>(RadioAvailability::kMaxBitmapLength + 1)));

        data.Init(builder.GetBytes(), builder.GetLength());
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);

        // Oversized RAM `bitLength` (`49` for 1250 us, bit 7 set) must fail with `kErrorParse`.
        builder.Init(oversizedRamFrame, sizeof(oversizedRamFrame));
        SuccessOrQuit(builder.AppendUint8(kThreadMacCmdId));
        SuccessOrQuit(builder.AppendUint8(kLinkRequestSubCmdId));
        SuccessOrQuit(builder.AppendUint<kBigEndian>(static_cast<uint32_t>(1)));
        SuccessOrQuit(builder.AppendUint8(kReqFlagRam));
        SuccessOrQuit(builder.AppendUint<kBigEndian>(static_cast<uint16_t>(0)));
        SuccessOrQuit(builder.AppendUint8(0x80 | 49));
        SuccessOrQuit(builder.AppendBytes(dummyBitmap, BytesForBitSize<uint16_t>(49)));

        data.Init(builder.GetBytes(), builder.GetLength());
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);
    }

    printf("TestLinkRequestCommand() passed\n");
}

//---------------------------------------------------------------------------------------------------------------------
// LinkResponseCommand Tests

static void PopulateDirtyLinkResponse(LinkResponseCommand::Info &aInfo)
{
    static const uint8_t kBitmap[] = {0x55};

    aInfo.mHasRam                 = true;
    aInfo.mHasSlw                 = true;
    aInfo.mHasClockAccuracy       = true;
    aInfo.mHasSupervisionInterval = true;
    aInfo.mSupervisionInterval    = 0x77;
    aInfo.mEchoedFrameCounter     = 0xcafebabe;
    SuccessOrQuit(aInfo.mRadioAvailability.Init(1000, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
    SuccessOrQuit(aInfo.mListenSchedule.Init(1000, 10, 2, 3, 4));
    aInfo.mClockAccuracy.SetClockAccuracy(11);
    aInfo.mClockAccuracy.SetUncertainty(22);
}

static void VerifyLinkResponseMatches(const LinkResponseCommand::Info &aActual,
                                      const LinkResponseCommand::Info &aExpected)
{
    VerifyOrQuit(aActual.mEchoedFrameCounter == aExpected.mEchoedFrameCounter);
    VerifyOrQuit(aActual.mHasRam == aExpected.mHasRam);
    VerifyOrQuit(aActual.mHasSlw == aExpected.mHasSlw);
    VerifyOrQuit(aActual.mHasClockAccuracy == aExpected.mHasClockAccuracy);
    VerifyOrQuit(aActual.mHasSupervisionInterval == aExpected.mHasSupervisionInterval);

    if (aExpected.mHasRam)
    {
        VerifyRadioAvailabilityMatches(aActual.mRadioAvailability, aExpected.mRadioAvailability);
    }

    if (aExpected.mHasSlw)
    {
        VerifyListenScheduleMatches(aActual.mListenSchedule, aExpected.mListenSchedule);
    }

    if (aExpected.mHasClockAccuracy)
    {
        VerifyClockAccuracyMatches(aActual.mClockAccuracy, aExpected.mClockAccuracy);
    }

    if (aExpected.mHasSupervisionInterval)
    {
        VerifyOrQuit(aActual.mSupervisionInterval == aExpected.mSupervisionInterval);
    }
}

static void VerifyLinkResponseEncodedBytes(const FrameBuilder              &aBuilder,
                                           const LinkResponseCommand::Info &aInfo,
                                           Radio::Time64                    aFrameTimestamp)
{
    FrameData data;
    uint8_t   byte;
    uint32_t  fc;
    uint8_t   expectedFlags;

    data.Init(aBuilder.GetBytes(), aBuilder.GetLength());

    SuccessOrQuit(data.ReadUint8(byte));
    VerifyOrQuit(byte == kThreadMacCmdId);

    SuccessOrQuit(data.ReadUint8(byte));
    VerifyOrQuit(byte == kLinkResponseSubCmdId);

    SuccessOrQuit(data.ReadUint<kBigEndian>(fc));
    VerifyOrQuit(fc == aInfo.mEchoedFrameCounter);

    expectedFlags = 0;
    expectedFlags |= aInfo.mHasRam ? kRespFlagRam : 0;
    expectedFlags |= aInfo.mHasSlw ? kRespFlagSlw : 0;
    expectedFlags |= aInfo.mHasClockAccuracy ? kRespFlagClockAccuracy : 0;
    expectedFlags |= aInfo.mHasSupervisionInterval ? kRespFlagSupervisionInterval : 0;

    if (expectedFlags != 0)
    {
        SuccessOrQuit(data.ReadUint8(byte));
        VerifyOrQuit(byte == expectedFlags);

        VerifySlotDefAndRamSlwBytes(data, aFrameTimestamp, aInfo.mHasRam ? &aInfo.mRadioAvailability : nullptr,
                                    aInfo.mHasSlw ? &aInfo.mListenSchedule : nullptr);

        if (aInfo.mHasClockAccuracy)
        {
            SuccessOrQuit(data.ReadUint8(byte));
            VerifyOrQuit(byte == aInfo.mClockAccuracy.GetClockAccuracy());
            SuccessOrQuit(data.ReadUint8(byte));
            VerifyOrQuit(byte == aInfo.mClockAccuracy.GetUncertainty());
        }

        if (aInfo.mHasSupervisionInterval)
        {
            SuccessOrQuit(data.ReadUint8(byte));
            VerifyOrQuit(byte == aInfo.mSupervisionInterval);
        }
    }

    VerifyOrQuit(data.GetLength() == 0);
}

void TestLinkResponseCommand(void)
{
    static const uint8_t                         kBitmap[]   = {0xd3, 0x40};
    static const RadioAvailability::SlotDuration kSlotDurs[] = {RadioAvailability::kSlotDuration625Usec,
                                                                RadioAvailability::kSlotDuration1250Usec};

    // Test all 16 combinations of (mHasRam, mHasSlw, mHasClockAccuracy, mHasSupervisionInterval).
    for (RadioAvailability::SlotDuration slotDur : kSlotDurs)
    {
        uint32_t slotDurUs = RadioAvailability::SlotDurationToUsec(slotDur);

        for (uint8_t mask = 0; mask < 16; mask++)
        {
            LinkResponseCommand::Info info;
            LinkResponseCommand::Info parsed;
            FrameBuilder              builder;
            FrameData                 frameData;
            uint8_t                   buffer[kMaxLinkCmdBufSize];
            Radio::Time64             startTime = kDefaultFrameTimestamp - 4 * slotDurUs + 75;

            info.Clear();
            info.mEchoedFrameCounter = 0x10203040 + mask;

            if (mask & 1)
            {
                info.mHasRam = true;
                SuccessOrQuit(info.mRadioAvailability.Init(startTime, slotDur, 10, kBitmap));
            }

            if (mask & 2)
            {
                info.mHasSlw = true;
                SuccessOrQuit(info.mListenSchedule.Init(startTime, 100, 17, 1 + (mask % 16), mask % 16));
            }

            if (mask & 4)
            {
                info.mHasClockAccuracy = true;
                info.mClockAccuracy.SetClockAccuracy(40 + mask);
                info.mClockAccuracy.SetUncertainty(10 + mask);
            }

            if (mask & 8)
            {
                info.mHasSupervisionInterval = true;
                info.mSupervisionInterval    = 0x20 + mask;
            }

            VerifyOrQuit(info.IsValid());

            memset(buffer, 0xff, sizeof(buffer));
            builder.Init(buffer, sizeof(buffer));
            SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
            VerifyLinkResponseEncodedBytes(builder, info, kDefaultFrameTimestamp);

            frameData.Init(builder.GetBytes(), builder.GetLength());
            PopulateDirtyLinkResponse(parsed);
            SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
            VerifyOrQuit(parsed.IsValid());
            VerifyLinkResponseMatches(parsed, info);

            VerifyPrepareBufferFailures(info, kDefaultFrameTimestamp);
            VerifyHeaderAndTruncationFailures<LinkResponseCommand::Info>(
                kLinkResponseSubCmdId, 6, builder.GetBytes(), builder.GetLength(), 0x0f, kDefaultFrameTimestamp);
        }
    }

    // Unspecified RAM/SLW combinations (`bitLength = 0` and/or `period = 0`) with `mHasRam` / `mHasSlw` set.
    {
        static const uint8_t kZeroRam[] = {
            kThreadMacCmdId, kLinkResponseSubCmdId, 0, 0, 0, 1, kRespFlagRam, 0x00, 0x00, 0x00,
        };
        static const uint8_t kZeroSlw[] = {
            kThreadMacCmdId, kLinkResponseSubCmdId, 0, 0, 0, 1, kRespFlagSlw, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        };

        LinkResponseCommand::Info parsed;
        FrameData                 frameData;

        for (uint8_t specMask = 0; specMask < 4; specMask++)
        {
            LinkResponseCommand::Info info;
            FrameBuilder              builder;
            uint8_t                   buffer[kMaxLinkCmdBufSize];
            bool                      expectedValid = (specMask == 3);

            info.Clear();
            info.mEchoedFrameCounter = 0x55aa0000 + specMask;
            info.mHasRam             = true;
            info.mHasSlw             = true;

            if (specMask & 1)
            {
                SuccessOrQuit(info.mRadioAvailability.Init(kDefaultFrameTimestamp + 125,
                                                           RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
            }

            if (specMask & 2)
            {
                SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp + 125, 65535, 12345,
                                                        ListenSchedule::kMaxMinDuration,
                                                        ListenSchedule::kMaxExtendedDuration));
            }

            VerifyOrQuit(info.IsValid() == expectedValid);

            builder.Init(buffer, sizeof(buffer));

            if (expectedValid)
            {
                SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
                VerifyLinkResponseEncodedBytes(builder, info, kDefaultFrameTimestamp);

                frameData.Init(builder.GetBytes(), builder.GetLength());
                PopulateDirtyLinkResponse(parsed);
                SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
                VerifyOrQuit(parsed.IsValid());
                VerifyLinkResponseMatches(parsed, info);
            }
            else
            {
                VerifyOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp) == kErrorInvalidArgs);
            }
        }

        // Wire RAM with `bitLength = 0` or SLW with `period = 0` must fail `ParseFrom()` with `kErrorParse`.
        frameData.Init(kZeroRam, sizeof(kZeroRam));
        VerifyOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp) == kErrorParse);

        frameData.Init(kZeroSlw, sizeof(kZeroSlw));
        VerifyOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp) == kErrorParse);
    }

    // Stride alignment between RAM and SLW (`IsValid()` and `PrepareIn()`).
    {
        LinkResponseCommand::Info info;
        LinkResponseCommand::Info parsed;
        FrameBuilder              builder;
        FrameData                 frameData;
        uint8_t                   buffer[kMaxLinkCmdBufSize];

        // Start times differing by 1 base slot (not stride-aligned).
        info.Clear();
        info.mHasRam = true;
        info.mHasSlw = true;
        SuccessOrQuit(
            info.mRadioAvailability.Init(kDefaultFrameTimestamp, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp + SlotGrid::kSlotDuration, 10, 0, 1, 0));
        VerifyOrQuit(!info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        VerifyOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp) == kErrorInvalidArgs);

        // Start times differing by 1 us (not stride-aligned).
        info.Clear();
        info.mHasRam = true;
        info.mHasSlw = true;
        SuccessOrQuit(
            info.mRadioAvailability.Init(kDefaultFrameTimestamp, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp + 1, 10, 0, 1, 0));
        VerifyOrQuit(!info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        VerifyOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp) == kErrorInvalidArgs);

        // Start times differing by an exact multiple of `kStrideDuration` (stride-aligned) must succeed and rebase
        // to the same start time.
        info.Clear();
        info.mEchoedFrameCounter = 0x12345678;
        info.mHasRam             = true;
        info.mHasSlw             = true;
        SuccessOrQuit(info.mRadioAvailability.Init(kDefaultFrameTimestamp + 200,
                                                   RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(
            info.mListenSchedule.Init(kDefaultFrameTimestamp + 200 + 3 * SlotGrid::kStrideDuration, 100, 7, 2, 3));
        VerifyOrQuit(info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
        VerifyOrQuit(info.mRadioAvailability.GetStartTime() == info.mListenSchedule.GetStartTime());
        VerifyLinkResponseEncodedBytes(builder, info, kDefaultFrameTimestamp);

        frameData.Init(builder.GetBytes(), builder.GetLength());
        PopulateDirtyLinkResponse(parsed);
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.IsValid());
        VerifyLinkResponseMatches(parsed, info);

        // Ignored when one of the `mHas*` flags is false.
        info.Clear();
        info.mHasRam = true;
        SuccessOrQuit(
            info.mRadioAvailability.Init(kDefaultFrameTimestamp, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp + 1, 10, 0, 1, 0));
        VerifyOrQuit(info.IsValid());

        // Unspecified RAM or SLW when its `mHas*` flag is set fails `IsValid()`.
        info.Clear();
        info.mHasRam = true;
        VerifyOrQuit(!info.IsValid());

        info.Clear();
        info.mHasSlw = true;
        VerifyOrQuit(!info.IsValid());

        info.Clear();
        VerifyOrQuit(info.IsValid());
    }

    // Forward compatibility: explicit 0x00 flags byte and unknown flag bits with trailing bytes.
    {
        static const uint8_t kExplicitZeroFlags[] = {kThreadMacCmdId, kLinkResponseSubCmdId, 0, 0, 0, 0x42, 0x00};
        static const uint8_t kUnknownFlagsWithTrailing[] = {
            kThreadMacCmdId,
            kLinkResponseSubCmdId,
            0x12,
            0x34,
            0x56,
            0x78,
            static_cast<uint8_t>(kRespFlagSupervisionInterval | 0x0f),
            0x99,
            0xaa,
            0xbb,
        };

        LinkResponseCommand::Info parsed;
        LinkResponseCommand::Info expected;
        FrameData                 frameData;

        expected.Clear();
        expected.mEchoedFrameCounter = 0x42;
        PopulateDirtyLinkResponse(parsed);
        frameData.Init(kExplicitZeroFlags, sizeof(kExplicitZeroFlags));
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.IsValid());
        VerifyLinkResponseMatches(parsed, expected);

        expected.Clear();
        expected.mEchoedFrameCounter     = 0x12345678;
        expected.mHasSupervisionInterval = true;
        expected.mSupervisionInterval    = 0x99;
        PopulateDirtyLinkResponse(parsed);
        frameData.Init(kUnknownFlagsWithTrailing, sizeof(kUnknownFlagsWithTrailing));
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.IsValid());
        VerifyLinkResponseMatches(parsed, expected);
    }

    printf("TestLinkResponseCommand() passed\n");
}

//---------------------------------------------------------------------------------------------------------------------
// LinkAcceptCommand Tests

static void PopulateDirtyLinkAccept(LinkAcceptCommand::Info &aInfo)
{
    aInfo.mHasSlw                 = true;
    aInfo.mHasSupervisionInterval = true;
    aInfo.mSupervisionInterval    = 0xfe;
    SuccessOrQuit(aInfo.mListenSchedule.Init(2000, 50, 7, 4, 2));
}

static void VerifyLinkAcceptMatches(const LinkAcceptCommand::Info &aActual, const LinkAcceptCommand::Info &aExpected)
{
    VerifyOrQuit(aActual.mHasSlw == aExpected.mHasSlw);
    VerifyOrQuit(aActual.mHasSupervisionInterval == aExpected.mHasSupervisionInterval);

    if (aExpected.mHasSlw)
    {
        VerifyListenScheduleMatches(aActual.mListenSchedule, aExpected.mListenSchedule);
    }

    if (aExpected.mHasSupervisionInterval)
    {
        VerifyOrQuit(aActual.mSupervisionInterval == aExpected.mSupervisionInterval);
    }
}

static void VerifyLinkAcceptEncodedBytes(const FrameBuilder            &aBuilder,
                                         const LinkAcceptCommand::Info &aInfo,
                                         Radio::Time64                  aFrameTimestamp)
{
    FrameData data;
    uint8_t   byte;
    uint8_t   expectedFlags;

    data.Init(aBuilder.GetBytes(), aBuilder.GetLength());

    SuccessOrQuit(data.ReadUint8(byte));
    VerifyOrQuit(byte == kThreadMacCmdId);

    SuccessOrQuit(data.ReadUint8(byte));
    VerifyOrQuit(byte == kLinkAcceptSubCmdId);

    expectedFlags = 0;
    expectedFlags |= aInfo.mHasSlw ? kAcceptFlagSlw : 0;
    expectedFlags |= aInfo.mHasSupervisionInterval ? kAcceptFlagSupervisionInterval : 0;

    if (expectedFlags != 0)
    {
        SuccessOrQuit(data.ReadUint8(byte));
        VerifyOrQuit(byte == expectedFlags);

        if (aInfo.mHasSlw)
        {
            VerifySlotDefAndRamSlwBytes(data, aFrameTimestamp, nullptr, &aInfo.mListenSchedule);
        }

        if (aInfo.mHasSupervisionInterval)
        {
            SuccessOrQuit(data.ReadUint8(byte));
            VerifyOrQuit(byte == aInfo.mSupervisionInterval);
        }
    }

    VerifyOrQuit(data.GetLength() == 0);
}

void TestLinkAcceptCommand(void)
{
    // Test all 4 combinations of (mHasSlw, mHasSupervisionInterval).
    for (uint8_t mask = 0; mask < 4; mask++)
    {
        LinkAcceptCommand::Info info;
        LinkAcceptCommand::Info parsed;
        FrameBuilder            builder;
        FrameData               frameData;
        uint8_t                 buffer[kMaxLinkCmdBufSize];

        info.Clear();

        if (mask & 1)
        {
            info.mHasSlw = true;
            SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp - 5 * SlotGrid::kSlotDuration + 33, 80, 12,
                                                    ListenSchedule::kMaxMinDuration,
                                                    ListenSchedule::kMaxExtendedDuration));
        }

        if (mask & 2)
        {
            info.mHasSupervisionInterval = true;
            info.mSupervisionInterval    = 0x40 + mask;
        }

        VerifyOrQuit(info.IsValid());

        memset(buffer, 0xff, sizeof(buffer));
        builder.Init(buffer, sizeof(buffer));
        SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
        VerifyLinkAcceptEncodedBytes(builder, info, kDefaultFrameTimestamp);

        frameData.Init(builder.GetBytes(), builder.GetLength());
        PopulateDirtyLinkAccept(parsed);
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.IsValid());
        VerifyLinkAcceptMatches(parsed, info);

        VerifyPrepareBufferFailures(info, kDefaultFrameTimestamp);
        VerifyHeaderAndTruncationFailures<LinkAcceptCommand::Info>(kLinkAcceptSubCmdId, 2, builder.GetBytes(),
                                                                   builder.GetLength(), 0x3f, kDefaultFrameTimestamp);
    }

    // `mHasSlw` with unspecified SLW (`period = 0`) fails `IsValid()`, `PrepareIn()`, and `ParseFrom()`.
    {
        static const uint8_t kZeroSlw[] = {
            kThreadMacCmdId, kLinkAcceptSubCmdId, kAcceptFlagSlw, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        };

        LinkAcceptCommand::Info info;
        LinkAcceptCommand::Info parsed;
        FrameBuilder            builder;
        FrameData               frameData;
        uint8_t                 buffer[kMaxLinkCmdBufSize];

        info.Clear();
        info.mHasSlw = true;
        VerifyOrQuit(!info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        VerifyOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp) == kErrorInvalidArgs);

        frameData.Init(kZeroSlw, sizeof(kZeroSlw));
        VerifyOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp) == kErrorParse);
    }

    // Forward compatibility: explicit 0x00 flags byte, unknown flag bits with trailing bytes.
    {
        static const uint8_t kExplicitZeroFlags[]        = {kThreadMacCmdId, kLinkAcceptSubCmdId, 0x00};
        static const uint8_t kUnknownFlagsWithTrailing[] = {
            kThreadMacCmdId,
            kLinkAcceptSubCmdId,
            static_cast<uint8_t>(kAcceptFlagSupervisionInterval | 0x3f),
            0xab,
            0xde,
            0xad,
        };

        LinkAcceptCommand::Info parsed;
        LinkAcceptCommand::Info expected;
        FrameData               frameData;

        expected.Clear();
        PopulateDirtyLinkAccept(parsed);
        frameData.Init(kExplicitZeroFlags, sizeof(kExplicitZeroFlags));
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyLinkAcceptMatches(parsed, expected);

        expected.Clear();
        expected.mHasSupervisionInterval = true;
        expected.mSupervisionInterval    = 0xab;
        PopulateDirtyLinkAccept(parsed);
        frameData.Init(kUnknownFlagsWithTrailing, sizeof(kUnknownFlagsWithTrailing));
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyLinkAcceptMatches(parsed, expected);
    }

    // Non-zero reserved SlotDefinition bits (`0b10`) and out-of-range offset (`10000`) fail with `kErrorParse`.
    {
        static const uint8_t kReservedSlotDef[] = {
            kThreadMacCmdId, kLinkAcceptSubCmdId, kAcceptFlagSlw, 0x80, 0x05, 0x00, 0x10, 0x00, 0x01, 0x00,
        };
        static const uint8_t kOutOfRangeSlotDef[] = {
            kThreadMacCmdId, kLinkAcceptSubCmdId, kAcceptFlagSlw, 0x27, 0x10, 0x00, 0x10, 0x00, 0x01, 0x00,
        };

        LinkAcceptCommand::Info info;
        FrameData               data;

        data.Init(kReservedSlotDef, sizeof(kReservedSlotDef));
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);

        data.Init(kOutOfRangeSlotDef, sizeof(kOutOfRangeSlotDef));
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);
    }

    printf("TestLinkAcceptCommand() passed\n");
}

//---------------------------------------------------------------------------------------------------------------------
// LinkUpdateCommand tests

static void PopulateDirtyLinkUpdate(LinkUpdateCommand::Info &aInfo)
{
    static const uint8_t kDirtyBitmap[] = {0xff, 0xff};

    aInfo.mHasRam                 = true;
    aInfo.mHasSlw                 = true;
    aInfo.mHasClockAccuracy       = true;
    aInfo.mHasSupervisionInterval = true;
    aInfo.mHasChannel             = true;
    aInfo.mSupervisionInterval    = 0xfe;
    aInfo.mChannel                = 0xfd;
    SuccessOrQuit(aInfo.mRadioAvailability.Init(12345, RadioAvailability::kSlotDuration1250Usec, 12, kDirtyBitmap));
    SuccessOrQuit(aInfo.mListenSchedule.Init(12345, 77, 13, 3, 4));
    aInfo.mClockAccuracy.SetClockAccuracy(0xcc);
    aInfo.mClockAccuracy.SetUncertainty(0xdd);
}

static void VerifyLinkUpdateMatches(const LinkUpdateCommand::Info &aActual, const LinkUpdateCommand::Info &aExpected)
{
    VerifyOrQuit(aActual.mHasRam == aExpected.mHasRam);
    VerifyOrQuit(aActual.mHasSlw == aExpected.mHasSlw);
    VerifyOrQuit(aActual.mHasClockAccuracy == aExpected.mHasClockAccuracy);
    VerifyOrQuit(aActual.mHasSupervisionInterval == aExpected.mHasSupervisionInterval);
    VerifyOrQuit(aActual.mHasChannel == aExpected.mHasChannel);

    if (aExpected.mHasRam)
    {
        VerifyRadioAvailabilityMatches(aActual.mRadioAvailability, aExpected.mRadioAvailability);
    }

    if (aExpected.mHasSlw)
    {
        VerifyListenScheduleMatches(aActual.mListenSchedule, aExpected.mListenSchedule);
    }

    if (aExpected.mHasClockAccuracy)
    {
        VerifyClockAccuracyMatches(aActual.mClockAccuracy, aExpected.mClockAccuracy);
    }

    if (aExpected.mHasSupervisionInterval)
    {
        VerifyOrQuit(aActual.mSupervisionInterval == aExpected.mSupervisionInterval);
    }

    if (aExpected.mHasChannel)
    {
        VerifyOrQuit(aActual.mChannel == aExpected.mChannel);
    }
}

static void VerifyLinkUpdateEncodedBytes(const FrameBuilder            &aBuilder,
                                         const LinkUpdateCommand::Info &aInfo,
                                         Radio::Time64                  aFrameTimestamp)
{
    FrameData data;
    uint8_t   cmdId;
    uint8_t   subCmdId;
    uint8_t   expectedFlags = 0;

    data.Init(aBuilder.GetBytes(), aBuilder.GetLength());

    SuccessOrQuit(data.ReadUint8(cmdId));
    VerifyOrQuit(cmdId == kThreadMacCmdId);

    SuccessOrQuit(data.ReadUint8(subCmdId));
    VerifyOrQuit(subCmdId == kLinkUpdateSubCmdId);

    expectedFlags |= (aInfo.mHasRam ? kUpdateFlagRam : 0);
    expectedFlags |= (aInfo.mHasSlw ? kUpdateFlagSlw : 0);
    expectedFlags |= (aInfo.mHasClockAccuracy ? kUpdateFlagClockAccuracy : 0);
    expectedFlags |= (aInfo.mHasSupervisionInterval ? kUpdateFlagSupervisionInterval : 0);
    expectedFlags |= (aInfo.mHasChannel ? kUpdateFlagChannel : 0);

    if (expectedFlags == 0)
    {
        VerifyOrQuit(data.GetLength() == 0);
        ExitNow();
    }

    {
        uint8_t flags;

        SuccessOrQuit(data.ReadUint8(flags));
        VerifyOrQuit(flags == expectedFlags);
    }

    VerifySlotDefAndRamSlwBytes(data, aFrameTimestamp, aInfo.mHasRam ? &aInfo.mRadioAvailability : nullptr,
                                aInfo.mHasSlw ? &aInfo.mListenSchedule : nullptr);

    if (aInfo.mHasClockAccuracy)
    {
        uint8_t accuracy;
        uint8_t uncertainty;

        SuccessOrQuit(data.ReadUint8(accuracy));
        SuccessOrQuit(data.ReadUint8(uncertainty));
        VerifyOrQuit(accuracy == aInfo.mClockAccuracy.GetClockAccuracy());
        VerifyOrQuit(uncertainty == aInfo.mClockAccuracy.GetUncertainty());
    }

    if (aInfo.mHasSupervisionInterval)
    {
        uint8_t supInterval;

        SuccessOrQuit(data.ReadUint8(supInterval));
        VerifyOrQuit(supInterval == aInfo.mSupervisionInterval);
    }

    if (aInfo.mHasChannel)
    {
        uint8_t channel;

        SuccessOrQuit(data.ReadUint8(channel));
        VerifyOrQuit(channel == aInfo.mChannel);
    }

    VerifyOrQuit(data.GetLength() == 0);

exit:
    return;
}

static void TestLinkUpdateCommand(void)
{
    static const uint8_t kBitmap[] = {0b10101100, 0b01010011};

    printf("TestLinkUpdateCommand()\n");

    // Exhaustive round-trip across all 32 combinations of the 5 optional flags.
    {
        for (uint8_t mask = 0; mask < (1 << 5); mask++)
        {
            LinkUpdateCommand::Info info;
            LinkUpdateCommand::Info parsed;
            FrameBuilder            builder;
            FrameData               frameData;
            uint8_t                 buffer[kMaxLinkCmdBufSize];
            Radio::Time64           gridStart = kDefaultFrameTimestamp - 2 * SlotGrid::kStrideDuration + 1234;

            info.Clear();

            if (mask & (1 << 0))
            {
                info.mHasRam = true;
                SuccessOrQuit(
                    info.mRadioAvailability.Init(gridStart, RadioAvailability::kSlotDuration625Usec, 13, kBitmap));
            }

            if (mask & (1 << 1))
            {
                info.mHasSlw = true;
                SuccessOrQuit(info.mListenSchedule.Init(gridStart, 320, 17, 2, 5));
            }

            if (mask & (1 << 2))
            {
                info.mHasClockAccuracy = true;
                info.mClockAccuracy.SetClockAccuracy(35);
                info.mClockAccuracy.SetUncertainty(6);
            }

            if (mask & (1 << 3))
            {
                info.mHasSupervisionInterval = true;
                info.mSupervisionInterval    = 50;
            }

            if (mask & (1 << 4))
            {
                info.mHasChannel = true;
                info.mChannel    = 20;
            }

            VerifyOrQuit(info.IsValid());

            builder.Init(buffer, sizeof(buffer));
            SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
            VerifyLinkUpdateEncodedBytes(builder, info, kDefaultFrameTimestamp);

            if (mask == 0)
            {
                // Empty Link Update omits the flags byte (only MAC Command ID + Sub-ID).
                VerifyOrQuit(builder.GetLength() == 2);
            }

            frameData.Init(builder.GetBytes(), builder.GetLength());
            PopulateDirtyLinkUpdate(parsed);
            SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
            VerifyOrQuit(parsed.IsValid());
            VerifyLinkUpdateMatches(parsed, info);

            VerifyPrepareBufferFailures(info, kDefaultFrameTimestamp);
            VerifyHeaderAndTruncationFailures<LinkUpdateCommand::Info>(
                kLinkUpdateSubCmdId, 2, builder.GetBytes(), builder.GetLength(), 0x07, kDefaultFrameTimestamp);
        }
    }

    // Unspecified RAM/SLW (`bitLength = 0` and/or `period = 0`) with `mHasRam` / `mHasSlw` set.
    {
        static const uint8_t kZeroRam[] = {
            kThreadMacCmdId, kLinkUpdateSubCmdId, kUpdateFlagRam, 0x00, 0x00, 0x00,
        };
        static const uint8_t kZeroSlw[] = {
            kThreadMacCmdId, kLinkUpdateSubCmdId, kUpdateFlagSlw, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        };

        LinkUpdateCommand::Info parsed;
        FrameData               frameData;

        for (uint8_t specMask = 0; specMask < 4; specMask++)
        {
            LinkUpdateCommand::Info info;
            FrameBuilder            builder;
            uint8_t                 buffer[kMaxLinkCmdBufSize];
            bool                    expectedValid = (specMask == 3);

            info.Clear();
            info.mHasRam = true;
            info.mHasSlw = true;

            if (specMask & 1)
            {
                SuccessOrQuit(info.mRadioAvailability.Init(kDefaultFrameTimestamp + 125,
                                                           RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
            }

            if (specMask & 2)
            {
                SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp + 125, 65535, 12345,
                                                        ListenSchedule::kMaxMinDuration,
                                                        ListenSchedule::kMaxExtendedDuration));
            }

            VerifyOrQuit(info.IsValid() == expectedValid);

            builder.Init(buffer, sizeof(buffer));

            if (expectedValid)
            {
                SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
                VerifyLinkUpdateEncodedBytes(builder, info, kDefaultFrameTimestamp);

                frameData.Init(builder.GetBytes(), builder.GetLength());
                PopulateDirtyLinkUpdate(parsed);
                SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
                VerifyOrQuit(parsed.IsValid());
                VerifyLinkUpdateMatches(parsed, info);
            }
            else
            {
                VerifyOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp) == kErrorInvalidArgs);
            }
        }

        frameData.Init(kZeroRam, sizeof(kZeroRam));
        VerifyOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp) == kErrorParse);

        frameData.Init(kZeroSlw, sizeof(kZeroSlw));
        VerifyOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp) == kErrorParse);
    }

    // Stride alignment between RAM and SLW (`IsValid()` and `PrepareIn()`).
    {
        LinkUpdateCommand::Info info;
        LinkUpdateCommand::Info parsed;
        FrameBuilder            builder;
        FrameData               frameData;
        uint8_t                 buffer[kMaxLinkCmdBufSize];

        // Start times differing by 1 base slot (not stride-aligned).
        info.Clear();
        info.mHasRam = true;
        info.mHasSlw = true;
        SuccessOrQuit(
            info.mRadioAvailability.Init(kDefaultFrameTimestamp, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp + SlotGrid::kSlotDuration, 10, 0, 1, 0));
        VerifyOrQuit(!info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        VerifyOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp) == kErrorInvalidArgs);

        // Start times differing by 1 us (not stride-aligned).
        info.Clear();
        info.mHasRam = true;
        info.mHasSlw = true;
        SuccessOrQuit(
            info.mRadioAvailability.Init(kDefaultFrameTimestamp, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp + 1, 10, 0, 1, 0));
        VerifyOrQuit(!info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        VerifyOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp) == kErrorInvalidArgs);

        // Start times differing by an exact multiple of `kStrideDuration` (stride-aligned) must succeed and rebase
        // to the same start time.
        info.Clear();
        info.mHasRam = true;
        info.mHasSlw = true;
        SuccessOrQuit(info.mRadioAvailability.Init(kDefaultFrameTimestamp + 200,
                                                   RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(
            info.mListenSchedule.Init(kDefaultFrameTimestamp + 200 + 3 * SlotGrid::kStrideDuration, 100, 7, 2, 3));
        VerifyOrQuit(info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
        VerifyOrQuit(info.mRadioAvailability.GetStartTime() == info.mListenSchedule.GetStartTime());
        VerifyLinkUpdateEncodedBytes(builder, info, kDefaultFrameTimestamp);

        frameData.Init(builder.GetBytes(), builder.GetLength());
        PopulateDirtyLinkUpdate(parsed);
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.IsValid());
        VerifyLinkUpdateMatches(parsed, info);
    }

    // `IsValid()` checks for channel validity.
    {
        static const uint8_t kBadChannels[] = {0, Radio::kChannelMin - 1, Radio::kChannelMax + 1, 255};

        LinkUpdateCommand::Info info;
        LinkUpdateCommand::Info parsed;
        FrameBuilder            builder;
        FrameData               frameData;
        uint8_t                 buffer[kMaxLinkCmdBufSize];

        // Invalid channel is ignored when `mHasChannel` is false.
        info.Clear();
        info.mChannel = 0;
        VerifyOrQuit(info.IsValid());

        for (uint8_t badChannel : kBadChannels)
        {
            info.Clear();
            info.mHasChannel = true;
            info.mChannel    = badChannel;
            VerifyOrQuit(!info.IsValid());

            builder.Init(buffer, sizeof(buffer));
            SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
            frameData.Init(builder.GetBytes(), builder.GetLength());
            SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
            VerifyOrQuit(parsed.mHasChannel);
            VerifyOrQuit(parsed.mChannel == badChannel);
            VerifyOrQuit(!parsed.IsValid());
        }

        for (uint8_t ch = Radio::kChannelMin; ch <= Radio::kChannelMax; ch++)
        {
            info.Clear();
            info.mHasChannel = true;
            info.mChannel    = ch;
            VerifyOrQuit(info.IsValid());
        }
    }

    // Forward compatibility: explicit 0x00 flags byte and unknown reserved flag bits (`0x07`) with trailing bytes.
    {
        static const uint8_t kExplicitZeroFlags[]        = {kThreadMacCmdId, kLinkUpdateSubCmdId, 0x00};
        static const uint8_t kUnknownFlagsWithTrailing[] = {
            kThreadMacCmdId,
            kLinkUpdateSubCmdId,
            static_cast<uint8_t>(kUpdateFlagSupervisionInterval | kUpdateFlagChannel | 0x07),
            0xab,
            15,
            0xde,
            0xad,
        };

        LinkUpdateCommand::Info parsed;
        LinkUpdateCommand::Info expected;
        FrameData               frameData;

        expected.Clear();
        PopulateDirtyLinkUpdate(parsed);
        frameData.Init(kExplicitZeroFlags, sizeof(kExplicitZeroFlags));
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.IsValid());
        VerifyLinkUpdateMatches(parsed, expected);

        expected.Clear();
        expected.mHasSupervisionInterval = true;
        expected.mSupervisionInterval    = 0xab;
        expected.mHasChannel             = true;
        expected.mChannel                = 15;
        PopulateDirtyLinkUpdate(parsed);
        frameData.Init(kUnknownFlagsWithTrailing, sizeof(kUnknownFlagsWithTrailing));
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.IsValid());
        VerifyLinkUpdateMatches(parsed, expected);
    }

    // Non-zero reserved SlotDefinition bits (`0b10`) and out-of-range offset (`10000`) fail with `kErrorParse`.
    {
        static const uint8_t kReservedSlotDef[] = {
            kThreadMacCmdId, kLinkUpdateSubCmdId, kUpdateFlagSlw, 0x80, 0x05, 0x00, 0x10, 0x00, 0x01, 0x00,
        };
        static const uint8_t kOutOfRangeSlotDef[] = {
            kThreadMacCmdId, kLinkUpdateSubCmdId, kUpdateFlagSlw, 0x27, 0x10, 0x00, 0x10, 0x00, 0x01, 0x00,
        };

        LinkUpdateCommand::Info info;
        FrameData               data;

        data.Init(kReservedSlotDef, sizeof(kReservedSlotDef));
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);

        data.Init(kOutOfRangeSlotDef, sizeof(kOutOfRangeSlotDef));
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);
    }

    printf("TestLinkUpdateCommand() passed\n");
}

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE

} // namespace ThreadDirect
} // namespace ot

int main(void)
{
#if OT_CONFIG_THREAD_DIRECT_ENABLE
    ot::ThreadDirect::TestLinkRequestCommand();
    ot::ThreadDirect::TestLinkResponseCommand();
    ot::ThreadDirect::TestLinkAcceptCommand();
    ot::ThreadDirect::TestLinkUpdateCommand();

    printf("All tests passed\n");
#else
    printf("Thread Direct is not enabled\n");
#endif

    return 0;
}
