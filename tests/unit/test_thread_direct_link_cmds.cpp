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
        VerifyOrQuit(aActual.GetSlotDuration() == aExpected.GetSlotDuration());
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

    if ((aRam != nullptr) && aRam->IsSpecified())
    {
        slotGrid = aRam;
    }
    else if ((aSlw != nullptr) && aSlw->IsSpecified())
    {
        slotGrid = aSlw;
    }

    SuccessOrQuit(aData.ReadUint<kBigEndian>(slotDef));

    if (slotGrid != nullptr)
    {
        uint16_t expectedDur    = static_cast<uint16_t>(slotGrid->GetSlotDuration());
        uint16_t expectedOffset = static_cast<uint16_t>(slotGrid->GetStartTime() - aFrameTimestamp);

        VerifyOrQuit(((slotDef >> 14) & 0x3) == expectedDur);
        VerifyOrQuit((slotDef & 0x3fff) == expectedOffset);
    }
    else
    {
        VerifyOrQuit(slotDef == 0);
    }

    if (aRam != nullptr)
    {
        uint8_t bitLength;
        uint8_t byteLength;

        SuccessOrQuit(aData.ReadUint8(bitLength));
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

        SuccessOrQuit(aData.ReadUint<kBigEndian>(period));
        SuccessOrQuit(aData.ReadUint<kBigEndian>(phase));
        SuccessOrQuit(aData.ReadUint8(durByte));

        VerifyOrQuit(period == aSlw->GetPeriod());
        VerifyOrQuit(phase == aSlw->GetPhase());

        if (aSlw->IsSpecified())
        {
            VerifyOrQuit(((durByte >> 4) & 0x0f) == (aSlw->GetMinDuration() - 1));
            VerifyOrQuit((durByte & 0x0f) == aSlw->GetExtendedDuration());
        }
        else
        {
            VerifyOrQuit(durByte == 0);
        }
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
    SuccessOrQuit(aInfo.mRadioAvailability.Init(1234, kSlotDuration625Usec, 8, kBitmap));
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
    static const uint8_t      kBitmap5[]  = {0b10110000};
    static const uint8_t      kBitmap13[] = {0xa5, 0xc8};
    static const SlotDuration kSlotDurs[] = {kSlotDuration625Usec, kSlotDuration1250Usec};

    // Test all 8 combinations of (mHasRam, mHasClockAccuracy, mHasChannel) across both slot durations.
    for (SlotDuration slotDur : kSlotDurs)
    {
        uint32_t slotDurUs = SlotDurationToUsec(slotDur);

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
        LinkRequestCommand::Info info;
        LinkRequestCommand::Info parsed;
        FrameBuilder             builder;
        FrameData                frameData;
        uint8_t                  buffer[kMaxLinkCmdBufSize];
        uint8_t                  maxBitmap[RadioAvailability::kMaxBitmapSize];

        // Unspecified RAM (`mHasRam = true`, `IsSpecified() = false`).
        info.Clear();
        info.mEchoedFrameCounter = 0x11223344;
        info.mHasRam             = true;
        VerifyOrQuit(info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
        VerifyLinkRequestEncodedBytes(builder, info, kDefaultFrameTimestamp);

        frameData.Init(builder.GetBytes(), builder.GetLength());
        PopulateDirtyLinkRequest(parsed);
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.mHasRam);
        VerifyOrQuit(!parsed.mRadioAvailability.IsSpecified());
        VerifyLinkRequestMatches(parsed, info);

        // Max bitmap length RAM with non-byte-aligned 5-bit RAM test as well.
        memset(maxBitmap, 0x5a, sizeof(maxBitmap));
        info.Clear();
        info.mEchoedFrameCounter = 0x55667788;
        info.mHasRam             = true;
        SuccessOrQuit(info.mRadioAvailability.Init(kDefaultFrameTimestamp + 250, kSlotDuration625Usec,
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
        SuccessOrQuit(info.mRadioAvailability.Init(kDefaultFrameTimestamp + 100, kSlotDuration1250Usec, 5, kBitmap5));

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

    // Malformed SlotDefinition (invalid slot duration bits `0b10`, `0b11`) and oversized RAM bitLength.
    {
        static const uint8_t kBadSlotDur2[] = {
            kThreadMacCmdId, kLinkRequestSubCmdId, 0, 0, 0, 1, kReqFlagRam, 0x80, 0x00, 0x08, 0xff,
        };
        static const uint8_t kBadSlotDur3[] = {
            kThreadMacCmdId, kLinkRequestSubCmdId, 0, 0, 0, 1, kReqFlagRam, 0xc0, 0x00, 0x08, 0xff,
        };

        LinkRequestCommand::Info info;
        FrameData                data;
        uint8_t                  oversizedRamFrame[kMaxLinkCmdBufSize];
        uint8_t                  dummyBitmap[RadioAvailability::kMaxBitmapSize + 1];
        FrameBuilder             builder;

        data.Init(kBadSlotDur2, sizeof(kBadSlotDur2));
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);

        data.Init(kBadSlotDur3, sizeof(kBadSlotDur3));
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);

        // Oversized RAM `bitLength` (`kMaxBitmapLength + 1`) with enough payload bytes must fail with `kErrorParse`.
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
    SuccessOrQuit(aInfo.mRadioAvailability.Init(1000, kSlotDuration625Usec, 8, kBitmap));
    SuccessOrQuit(aInfo.mListenSchedule.Init(1000, kSlotDuration625Usec, 10, 2, 3, 4));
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
    static const uint8_t      kBitmap[]   = {0xd3, 0x40};
    static const SlotDuration kSlotDurs[] = {kSlotDuration625Usec, kSlotDuration1250Usec};

    // Test all 16 combinations of (mHasRam, mHasSlw, mHasClockAccuracy, mHasSupervisionInterval).
    for (SlotDuration slotDur : kSlotDurs)
    {
        uint32_t slotDurUs = SlotDurationToUsec(slotDur);

        for (uint8_t mask = 0; mask < 16; mask++)
        {
            LinkResponseCommand::Info info;
            LinkResponseCommand::Info parsed;
            FrameBuilder              builder;
            FrameData                 frameData;
            uint8_t                   buffer[kMaxLinkCmdBufSize];

            info.Clear();
            info.mEchoedFrameCounter = 0x10203040 + mask;

            if (mask & 1)
            {
                info.mHasRam = true;
                SuccessOrQuit(
                    info.mRadioAvailability.Init(kDefaultFrameTimestamp - 4 * slotDurUs + 75, slotDur, 10, kBitmap));
            }

            if (mask & 2)
            {
                info.mHasSlw = true;
                // Shifted by +6 slots relative to RAM (aligned, different anchor before rebasing).
                SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp + 2 * slotDurUs + 75, slotDur, 100, 17,
                                                        1 + (mask % 16), mask % 16));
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
        for (uint8_t specMask = 0; specMask < 4; specMask++)
        {
            LinkResponseCommand::Info info;
            LinkResponseCommand::Info parsed;
            FrameBuilder              builder;
            FrameData                 frameData;
            uint8_t                   buffer[kMaxLinkCmdBufSize];

            info.Clear();
            info.mEchoedFrameCounter = 0x55aa0000 + specMask;
            info.mHasRam             = true;
            info.mHasSlw             = true;

            if (specMask & 1)
            {
                SuccessOrQuit(
                    info.mRadioAvailability.Init(kDefaultFrameTimestamp + 125, kSlotDuration625Usec, 8, kBitmap));
            }

            if (specMask & 2)
            {
                SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp + 125, kSlotDuration625Usec, 65535,
                                                        12345, ListenSchedule::kMaxMinDuration,
                                                        ListenSchedule::kMaxExtendedDuration));
            }

            VerifyOrQuit(info.IsValid());

            builder.Init(buffer, sizeof(buffer));
            SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
            VerifyLinkResponseEncodedBytes(builder, info, kDefaultFrameTimestamp);

            frameData.Init(builder.GetBytes(), builder.GetLength());
            PopulateDirtyLinkResponse(parsed);
            SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
            VerifyOrQuit(parsed.IsValid());
            VerifyLinkResponseMatches(parsed, info);
        }
    }

    // Alignment mismatch between RAM and SLW (`IsValid()` returns false, `PrepareIn()` returns `kErrorInvalidArgs`).
    {
        LinkResponseCommand::Info info;
        FrameBuilder              builder;
        uint8_t                   buffer[kMaxLinkCmdBufSize];

        // Different slot durations.
        info.Clear();
        info.mHasRam = true;
        info.mHasSlw = true;
        SuccessOrQuit(info.mRadioAvailability.Init(kDefaultFrameTimestamp, kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp, kSlotDuration1250Usec, 10, 0, 1, 0));
        VerifyOrQuit(!info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        VerifyOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp) == kErrorInvalidArgs);

        // Same slot duration, unaligned start times.
        info.Clear();
        info.mHasRam = true;
        info.mHasSlw = true;
        SuccessOrQuit(info.mRadioAvailability.Init(kDefaultFrameTimestamp, kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp + 1, kSlotDuration625Usec, 10, 0, 1, 0));
        VerifyOrQuit(!info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        VerifyOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp) == kErrorInvalidArgs);

        // Ignored when one of the `mHas*` flags is false.
        info.mHasSlw = false;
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
    SuccessOrQuit(aInfo.mListenSchedule.Init(2000, kSlotDuration1250Usec, 50, 7, 4, 2));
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
    static const SlotDuration kSlotDurs[] = {kSlotDuration625Usec, kSlotDuration1250Usec};

    // Test all 4 combinations of (mHasSlw, mHasSupervisionInterval) across both slot durations.
    for (SlotDuration slotDur : kSlotDurs)
    {
        uint32_t slotDurUs = SlotDurationToUsec(slotDur);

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
                SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp - 5 * slotDurUs + 33, slotDur, 80, 12,
                                                        ListenSchedule::kMaxMinDuration,
                                                        ListenSchedule::kMaxExtendedDuration));
            }

            if (mask & 2)
            {
                info.mHasSupervisionInterval = true;
                info.mSupervisionInterval    = 0x40 + mask;
            }

            memset(buffer, 0xff, sizeof(buffer));
            builder.Init(buffer, sizeof(buffer));
            SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
            VerifyLinkAcceptEncodedBytes(builder, info, kDefaultFrameTimestamp);

            frameData.Init(builder.GetBytes(), builder.GetLength());
            PopulateDirtyLinkAccept(parsed);
            SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
            VerifyLinkAcceptMatches(parsed, info);

            VerifyPrepareBufferFailures(info, kDefaultFrameTimestamp);
            VerifyHeaderAndTruncationFailures<LinkAcceptCommand::Info>(
                kLinkAcceptSubCmdId, 2, builder.GetBytes(), builder.GetLength(), 0x3f, kDefaultFrameTimestamp);
        }
    }

    // `mHasSlw` with unspecified SLW (`period = 0`).
    {
        LinkAcceptCommand::Info info;
        LinkAcceptCommand::Info parsed;
        FrameBuilder            builder;
        FrameData               frameData;
        uint8_t                 buffer[kMaxLinkCmdBufSize];

        info.Clear();
        info.mHasSlw = true;

        builder.Init(buffer, sizeof(buffer));
        SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
        VerifyLinkAcceptEncodedBytes(builder, info, kDefaultFrameTimestamp);

        frameData.Init(builder.GetBytes(), builder.GetLength());
        PopulateDirtyLinkAccept(parsed);
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.mHasSlw);
        VerifyOrQuit(!parsed.mListenSchedule.IsSpecified());
        VerifyLinkAcceptMatches(parsed, info);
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

    // Invalid slot duration bits (`0b10`, `0b11`).
    {
        static const uint8_t kBadSlotDur[] = {
            kThreadMacCmdId, kLinkAcceptSubCmdId, kAcceptFlagSlw, 0x80, 0x00, 0x00, 0x10, 0x00, 0x01, 0x00,
        };

        LinkAcceptCommand::Info info;
        FrameData               data;

        data.Init(kBadSlotDur, sizeof(kBadSlotDur));
        VerifyOrQuit(info.ParseFrom(data, kDefaultFrameTimestamp) == kErrorParse);
    }

    printf("TestLinkAcceptCommand() passed\n");
}

//---------------------------------------------------------------------------------------------------------------------
// LinkUpdateCommand Tests

static void PopulateDirtyLinkUpdate(LinkUpdateCommand::Info &aInfo)
{
    static const uint8_t kBitmap[] = {0xf0};

    aInfo.mHasRam                 = true;
    aInfo.mHasSlw                 = true;
    aInfo.mHasClockAccuracy       = true;
    aInfo.mHasSupervisionInterval = true;
    aInfo.mHasChannel             = true;
    aInfo.mSupervisionInterval    = 0x33;
    aInfo.mChannel                = Radio::kChannelMax;
    SuccessOrQuit(aInfo.mRadioAvailability.Init(3000, kSlotDuration625Usec, 8, kBitmap));
    SuccessOrQuit(aInfo.mListenSchedule.Init(3000, kSlotDuration625Usec, 25, 4, 2, 1));
    aInfo.mClockAccuracy.SetClockAccuracy(77);
    aInfo.mClockAccuracy.SetUncertainty(66);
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
    uint8_t   byte;
    uint8_t   expectedFlags;

    data.Init(aBuilder.GetBytes(), aBuilder.GetLength());

    SuccessOrQuit(data.ReadUint8(byte));
    VerifyOrQuit(byte == kThreadMacCmdId);

    SuccessOrQuit(data.ReadUint8(byte));
    VerifyOrQuit(byte == kLinkUpdateSubCmdId);

    expectedFlags = 0;
    expectedFlags |= aInfo.mHasRam ? kUpdateFlagRam : 0;
    expectedFlags |= aInfo.mHasSlw ? kUpdateFlagSlw : 0;
    expectedFlags |= aInfo.mHasClockAccuracy ? kUpdateFlagClockAccuracy : 0;
    expectedFlags |= aInfo.mHasSupervisionInterval ? kUpdateFlagSupervisionInterval : 0;
    expectedFlags |= aInfo.mHasChannel ? kUpdateFlagChannel : 0;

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

        if (aInfo.mHasChannel)
        {
            SuccessOrQuit(data.ReadUint8(byte));
            VerifyOrQuit(byte == aInfo.mChannel);
        }
    }

    VerifyOrQuit(data.GetLength() == 0);
}

void TestLinkUpdateCommand(void)
{
    static const uint8_t      kBitmap[]   = {0x9c, 0x80};
    static const SlotDuration kSlotDurs[] = {kSlotDuration625Usec, kSlotDuration1250Usec};

    // Test all 32 combinations of the 5 flags across both slot durations.
    for (SlotDuration slotDur : kSlotDurs)
    {
        uint32_t slotDurUs = SlotDurationToUsec(slotDur);

        for (uint8_t mask = 0; mask < 32; mask++)
        {
            LinkUpdateCommand::Info info;
            LinkUpdateCommand::Info parsed;
            FrameBuilder            builder;
            FrameData               frameData;
            uint8_t                 buffer[kMaxLinkCmdBufSize];

            info.Clear();

            if (mask & 1)
            {
                info.mHasRam = true;
                SuccessOrQuit(
                    info.mRadioAvailability.Init(kDefaultFrameTimestamp - 2 * slotDurUs + 50, slotDur, 9, kBitmap));
            }

            if (mask & 2)
            {
                info.mHasSlw = true;
                SuccessOrQuit(
                    info.mListenSchedule.Init(kDefaultFrameTimestamp + 3 * slotDurUs + 50, slotDur, 40, 5, 1, 3));
            }

            if (mask & 4)
            {
                info.mHasClockAccuracy = true;
                info.mClockAccuracy.SetClockAccuracy(mask);
                info.mClockAccuracy.SetUncertainty(mask + 1);
            }

            if (mask & 8)
            {
                info.mHasSupervisionInterval = true;
                info.mSupervisionInterval    = 0x80 + mask;
            }

            if (mask & 16)
            {
                info.mHasChannel = true;
                info.mChannel    = Radio::kChannelMin + (mask % (Radio::kChannelMax - Radio::kChannelMin + 1));
            }

            VerifyOrQuit(info.IsValid());

            memset(buffer, 0xff, sizeof(buffer));
            builder.Init(buffer, sizeof(buffer));
            SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
            VerifyLinkUpdateEncodedBytes(builder, info, kDefaultFrameTimestamp);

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

    // `IsValid()` and `PrepareIn()` checks for unaligned RAM/SLW and invalid channels.
    {
        LinkUpdateCommand::Info info;
        FrameBuilder            builder;
        uint8_t                 buffer[kMaxLinkCmdBufSize];

        // Unaligned RAM and SLW.
        info.Clear();
        info.mHasRam = true;
        info.mHasSlw = true;
        SuccessOrQuit(info.mRadioAvailability.Init(kDefaultFrameTimestamp, kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(info.mListenSchedule.Init(kDefaultFrameTimestamp + 10, kSlotDuration625Usec, 20, 0, 1, 0));
        VerifyOrQuit(!info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        VerifyOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp) == kErrorInvalidArgs);

        // Invalid channel.
        info.Clear();
        info.mHasChannel = true;
        info.mChannel    = Radio::kChannelMax + 1;
        VerifyOrQuit(!info.IsValid());

        info.mHasChannel = false;
        VerifyOrQuit(info.IsValid());
    }

    // Clearing RAM and SLW (`bitLength = 0`, `period = 0`) while keeping `mHasRam` and `mHasSlw` set.
    {
        LinkUpdateCommand::Info info;
        LinkUpdateCommand::Info parsed;
        FrameBuilder            builder;
        FrameData               frameData;
        uint8_t                 buffer[kMaxLinkCmdBufSize];

        info.Clear();
        info.mHasRam = true;
        info.mHasSlw = true;
        VerifyOrQuit(info.IsValid());

        builder.Init(buffer, sizeof(buffer));
        SuccessOrQuit(info.PrepareIn(builder, kDefaultFrameTimestamp));
        VerifyLinkUpdateEncodedBytes(builder, info, kDefaultFrameTimestamp);

        frameData.Init(builder.GetBytes(), builder.GetLength());
        PopulateDirtyLinkUpdate(parsed);
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.IsValid());
        VerifyOrQuit(parsed.mHasRam && !parsed.mRadioAvailability.IsSpecified());
        VerifyOrQuit(parsed.mHasSlw && !parsed.mListenSchedule.IsSpecified());
    }

    // Forward compatibility: explicit 0x00 flags byte and unknown flag bits with trailing bytes.
    {
        static const uint8_t kExplicitZeroFlags[]        = {kThreadMacCmdId, kLinkUpdateSubCmdId, 0x00};
        static const uint8_t kUnknownFlagsWithTrailing[] = {
            kThreadMacCmdId,
            kLinkUpdateSubCmdId,
            static_cast<uint8_t>(kUpdateFlagChannel | 0x07),
            Radio::kChannelMin,
            0xde,
            0xad,
            0xbe,
            0xef,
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
        expected.mHasChannel = true;
        expected.mChannel    = Radio::kChannelMin;
        PopulateDirtyLinkUpdate(parsed);
        frameData.Init(kUnknownFlagsWithTrailing, sizeof(kUnknownFlagsWithTrailing));
        SuccessOrQuit(parsed.ParseFrom(frameData, kDefaultFrameTimestamp));
        VerifyOrQuit(parsed.IsValid());
        VerifyLinkUpdateMatches(parsed, expected);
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
