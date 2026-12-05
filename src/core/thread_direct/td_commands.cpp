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

/**
 * @file
 *   This file includes implementation of Thread Direct Command Frames.
 */

#include "td_commands.hpp"

#if OT_CONFIG_THREAD_DIRECT_ENABLE

#include "common/bit_utils.hpp"
#include "common/code_utils.hpp"
#include "common/debug.hpp"
#include "common/encoding.hpp"
#include "common/num_utils.hpp"
#include "mac/mac_frame.hpp"
#include "radio/radio.hpp"

namespace ot {
namespace ThreadDirect {

//---------------------------------------------------------------------------------------------------------------------
// CommandUtils

Error CommandUtils::ParseCommandHeader(SubCmdId aSubCmdId, FrameData &aPayloadData)
{
    Error   error = kErrorParse;
    uint8_t byte;

    SuccessOrExit(aPayloadData.ReadUint8(byte));
    VerifyOrExit(byte == Mac::Frame::kCmdThread);

    SuccessOrExit(aPayloadData.ReadUint8(byte));
    VerifyOrExit(byte == aSubCmdId);

    error = kErrorNone;

exit:
    return error;
}

Error CommandUtils::AppendCommandHeader(SubCmdId aSubCmdId, FrameBuilder &aBuilder)
{
    Error error;

    SuccessOrExit(error = aBuilder.AppendUint8(Mac::Frame::kCmdThread));
    error = aBuilder.AppendUint8(aSubCmdId);

exit:
    return error;
}

Error CommandUtils::ParseRamAndSlw(FrameData         &aPayloadData,
                                   Radio::Time64      aFrameTimestamp,
                                   RadioAvailability *aRadioAvailability,
                                   ListenSchedule    *aListenSchedule)
{
    Error         error = kErrorNone;
    Radio::Time64 startTime;
    SlotDuration  slotDuration;

    VerifyOrExit((aRadioAvailability != nullptr) || (aListenSchedule != nullptr));

    SuccessOrExit(error = ParseSlotDefinition(aPayloadData, aFrameTimestamp, startTime, slotDuration));

    if (aRadioAvailability != nullptr)
    {
        SuccessOrExit(error = ParseRam(aPayloadData, startTime, slotDuration, *aRadioAvailability));
    }

    if (aListenSchedule != nullptr)
    {
        SuccessOrExit(error = ParseSlw(aPayloadData, startTime, slotDuration, *aListenSchedule));
    }

exit:
    return error;
}

Error CommandUtils::AppendRamAndSlw(FrameBuilder      &aBuilder,
                                    Radio::Time64      aFrameTimestamp,
                                    RadioAvailability *aRadioAvailability,
                                    ListenSchedule    *aListenSchedule)
{
    Error           error    = kErrorNone;
    const SlotGrid *slotGrid = nullptr;

    VerifyOrExit((aRadioAvailability != nullptr) || (aListenSchedule != nullptr));

    if ((aRadioAvailability != nullptr) && aRadioAvailability->IsSpecified())
    {
        aRadioAvailability->RebaseStartTime(aFrameTimestamp);
        slotGrid = aRadioAvailability;
    }

    if ((aListenSchedule != nullptr) && aListenSchedule->IsSpecified())
    {
        aListenSchedule->RebaseStartTime(aFrameTimestamp);

        if (slotGrid == nullptr)
        {
            slotGrid = aListenSchedule;
        }
        else
        {
            VerifyOrExit(aListenSchedule->IsSlotGridAlignedWith(*slotGrid), error = kErrorInvalidArgs);
        }
    }

    if (slotGrid != nullptr)
    {
        SuccessOrExit(error = AppendSlotDefinition(aBuilder, aFrameTimestamp, *slotGrid));
    }
    else
    {
        SuccessOrExit(error = aBuilder.AppendUint<kBigEndian>(static_cast<uint16_t>(0)));
    }

    if (aRadioAvailability != nullptr)
    {
        SuccessOrExit(error = AppendRam(aBuilder, *aRadioAvailability));
    }

    if (aListenSchedule != nullptr)
    {
        SuccessOrExit(error = AppendSlw(aBuilder, *aListenSchedule));
    }

exit:
    return error;
}

Error CommandUtils::ParseSlotDefinition(FrameData     &aPayloadData,
                                        Radio::Time64  aFrameTimestamp,
                                        Radio::Time64 &aStartTime,
                                        SlotDuration  &aSlotDuration)
{
    Error    error = kErrorNone;
    uint16_t slotDef;
    uint16_t rawDuration;
    uint16_t slotOffset;

    SuccessOrExit(error = aPayloadData.ReadUint<kBigEndian>(slotDef));

    rawDuration = ReadBits<uint16_t, kSlotDurationMask>(slotDef);
    slotOffset  = ReadBits<uint16_t, kSlotOffsetMask>(slotDef);

    VerifyOrExit(IsSlotDurationValid(rawDuration), error = kErrorParse);

    aStartTime    = aFrameTimestamp + slotOffset;
    aSlotDuration = static_cast<SlotDuration>(rawDuration);

exit:
    return error;
}

Error CommandUtils::AppendSlotDefinition(FrameBuilder   &aBuilder,
                                         Radio::Time64   aFrameTimestamp,
                                         const SlotGrid &aSlotGrid)
{
    // Caller must ensure `aSlotGrid` is rebased so its start time is at or after
    // `aFrameTimestamp` within `kMaxSlotOffset`.

    uint16_t slotDef = 0;
    uint64_t offset;

    OT_ASSERT(aSlotGrid.GetStartTime() >= aFrameTimestamp);

    offset = aSlotGrid.GetStartTime() - aFrameTimestamp;
    OT_ASSERT(offset <= kMaxSlotOffset);

    WriteBits<uint16_t, kSlotDurationMask>(slotDef, aSlotGrid.GetSlotDuration());
    WriteBits<uint16_t, kSlotOffsetMask>(slotDef, static_cast<uint16_t>(offset));

    return aBuilder.AppendUint<kBigEndian>(slotDef);
}

Error CommandUtils::ParseRam(FrameData         &aPayloadData,
                             Radio::Time64      aStartTime,
                             SlotDuration       aSlotDuration,
                             RadioAvailability &aRadioAvailability)
{
    Error    error;
    uint8_t  bitLength;
    uint16_t length;

    SuccessOrExit(error = aPayloadData.ReadUint8(bitLength));

    length = BytesForBitSize<uint16_t>(bitLength);

    VerifyOrExit(aPayloadData.CanRead(length), error = kErrorParse);

    VerifyOrExit(aRadioAvailability.Init(aStartTime, aSlotDuration, bitLength, aPayloadData.GetBytes()) == kErrorNone,
                 error = kErrorParse);
    aPayloadData.SkipOver(length);

exit:
    return error;
}

Error CommandUtils::AppendRam(FrameBuilder &aBuilder, const RadioAvailability &aRadioAvailability)
{
    Error   error;
    uint8_t bitLength = aRadioAvailability.GetBitLength();

    SuccessOrExit(error = aBuilder.AppendUint8(bitLength));
    error = aBuilder.AppendBytes(aRadioAvailability.GetBitmap(), BytesForBitSize(bitLength));

exit:
    return error;
}

Error CommandUtils::ParseSlw(FrameData      &aPayloadData,
                             Radio::Time64   aStartTime,
                             SlotDuration    aSlotDuration,
                             ListenSchedule &aListenSchedule)
{
    Error    error = kErrorNone;
    uint16_t period;
    uint16_t phase;
    uint8_t  durationByte;
    uint8_t  minDuration;
    uint8_t  extendedDuration;

    SuccessOrExit(error = aPayloadData.ReadUint<kBigEndian>(period));
    SuccessOrExit(error = aPayloadData.ReadUint<kBigEndian>(phase));
    SuccessOrExit(error = aPayloadData.ReadUint8(durationByte));

    minDuration      = ReadBits<uint8_t, kSlwMinDurationMask>(durationByte) + 1;
    extendedDuration = ReadBits<uint8_t, kSlwExtendedDurationMask>(durationByte);

    error = aListenSchedule.Init(aStartTime, aSlotDuration, period, phase, minDuration, extendedDuration);

exit:
    return error;
}

Error CommandUtils::AppendSlw(FrameBuilder &aBuilder, const ListenSchedule &aListenSchedule)
{
    Error   error;
    uint8_t durationByte = 0;

    SuccessOrExit(error = aBuilder.AppendUint<kBigEndian>(aListenSchedule.GetPeriod()));
    SuccessOrExit(error = aBuilder.AppendUint<kBigEndian>(aListenSchedule.GetPhase()));

    if (aListenSchedule.IsSpecified())
    {
        WriteBits<uint8_t, kSlwMinDurationMask>(durationByte, aListenSchedule.GetMinDuration() - 1);
        WriteBits<uint8_t, kSlwExtendedDurationMask>(durationByte, aListenSchedule.GetExtendedDuration());
    }

    error = aBuilder.AppendUint8(durationByte);

exit:
    return error;
}

Error CommandUtils::ParseClockAccuracy(FrameData &aPayloadData, Mac::CslAccuracy &aClockAccuracy)
{
    Error   error;
    uint8_t accuracy;
    uint8_t uncertainty;

    SuccessOrExit(error = aPayloadData.ReadUint8(accuracy));
    SuccessOrExit(error = aPayloadData.ReadUint8(uncertainty));

    aClockAccuracy.SetClockAccuracy(accuracy);
    aClockAccuracy.SetUncertainty(uncertainty);

exit:
    return error;
}

Error CommandUtils::AppendClockAccuracy(FrameBuilder &aBuilder, const Mac::CslAccuracy &aClockAccuracy)
{
    Error error;

    SuccessOrExit(error = aBuilder.AppendUint8(aClockAccuracy.GetClockAccuracy()));
    error = aBuilder.AppendUint8(aClockAccuracy.GetUncertainty());

exit:
    return error;
}

//---------------------------------------------------------------------------------------------------------------------
// WakeCommand

bool WakeCommand::Info::IsValid(void) const
{
    bool valid = false;

    if (mHasConnParams)
    {
        VerifyOrExit(IsValueInRange(mRetryInterval, kMinRetryInterval, kMaxRetryInterval));
        VerifyOrExit(mRetryCount <= kMaxRetryCount);
    }

    if (mHasChannel)
    {
        VerifyOrExit(Radio::IsChannelValid(mChannel));
    }

    valid = true;

exit:
    return valid;
}

Error WakeCommand::Info::ParseFrom(const FrameData &aPayloadData)
{
    Error     error;
    FrameData payloadData = aPayloadData;
    uint8_t   flags;

    Clear();

    SuccessOrExit(error = ParseCommandHeader(kSubCmdWake, payloadData));

    if (payloadData.ReadUint8(flags) != kErrorNone)
    {
        // Empty payload indicates all flags are zero.
        ExitNow();
    }

    if (flags & kFlagRendezvousTime)
    {
        SuccessOrExit(error = payloadData.ReadUint8(mRendezvousTime));
        mHasRendezvousTime = true;
    }

    if (flags & kFlagConnParams)
    {
        uint8_t byte;

        SuccessOrExit(error = payloadData.ReadUint8(byte));
        mHasConnParams = true;
        mRetryInterval = ReadBits<uint8_t, kRetryIntervalMask>(byte);
        mRetryCount    = ReadBits<uint8_t, kRetryCountMask>(byte);
    }

    if (flags & kFlagChannel)
    {
        SuccessOrExit(error = payloadData.ReadUint8(mChannel));
        mHasChannel = true;
    }

    if (flags & kFlagActionSelect)
    {
        SuccessOrExit(error = payloadData.ReadUint8(mActionSelect));
        mHasActionSelect = true;
    }

exit:
    return error;
}

Error WakeCommand::Info::PrepareIn(FrameBuilder &aBuilder) const
{
    Error   error;
    uint8_t flags;

    SuccessOrExit(error = AppendCommandHeader(kSubCmdWake, aBuilder));

    flags = 0;
    flags |= (mHasRendezvousTime ? kFlagRendezvousTime : 0);
    flags |= (mHasConnParams ? kFlagConnParams : 0);
    flags |= (mHasChannel ? kFlagChannel : 0);
    flags |= (mHasActionSelect ? kFlagActionSelect : 0);

    if (flags == 0)
    {
        ExitNow();
    }

    SuccessOrExit(error = aBuilder.AppendUint8(flags));

    if (mHasRendezvousTime)
    {
        SuccessOrExit(error = aBuilder.AppendUint8(mRendezvousTime));
    }

    if (mHasConnParams)
    {
        uint8_t byte = 0;

        WriteBits<uint8_t, kRetryIntervalMask>(byte, mRetryInterval);
        WriteBits<uint8_t, kRetryCountMask>(byte, mRetryCount);
        SuccessOrExit(error = aBuilder.AppendUint8(byte));
    }

    if (mHasChannel)
    {
        SuccessOrExit(error = aBuilder.AppendUint8(mChannel));
    }

    if (mHasActionSelect)
    {
        SuccessOrExit(error = aBuilder.AppendUint8(mActionSelect));
    }

exit:
    return error;
}

//---------------------------------------------------------------------------------------------------------------------
// LinkRequestCommand

bool LinkRequestCommand::Info::IsValid(void) const
{
    bool valid = false;

    if (mHasChannel)
    {
        VerifyOrExit(Radio::IsChannelValid(mChannel));
    }

    valid = true;

exit:
    return valid;
}

Error LinkRequestCommand::Info::ParseFrom(const FrameData &aPayloadData, Radio::Time64 aFrameTimestamp)
{
    Error     error;
    FrameData payloadData = aPayloadData;
    uint8_t   flags;

    Clear();

    SuccessOrExit(error = ParseCommandHeader(kSubCmdLinkRequest, payloadData));

    SuccessOrExit(error = payloadData.ReadUint<kBigEndian>(mEchoedFrameCounter));

    if (payloadData.ReadUint8(flags) != kErrorNone)
    {
        // Omitted flags byte indicates all flags are zero.
        ExitNow();
    }

    if (flags & kFlagRam)
    {
        SuccessOrExit(error = ParseRamAndSlw(payloadData, aFrameTimestamp, &mRadioAvailability, nullptr));
        mHasRam = true;
    }

    if (flags & kFlagClockAccuracy)
    {
        SuccessOrExit(error = ParseClockAccuracy(payloadData, mClockAccuracy));
        mHasClockAccuracy = true;
    }

    if (flags & kFlagChannel)
    {
        SuccessOrExit(error = payloadData.ReadUint8(mChannel));
        mHasChannel = true;
    }

exit:
    return error;
}

Error LinkRequestCommand::Info::PrepareIn(FrameBuilder &aBuilder, Radio::Time64 aFrameTimestamp)
{
    Error   error;
    uint8_t flags;

    SuccessOrExit(error = AppendCommandHeader(kSubCmdLinkRequest, aBuilder));

    SuccessOrExit(error = aBuilder.AppendUint<kBigEndian>(mEchoedFrameCounter));

    flags = 0;
    flags |= (mHasRam ? kFlagRam : 0);
    flags |= (mHasClockAccuracy ? kFlagClockAccuracy : 0);
    flags |= (mHasChannel ? kFlagChannel : 0);

    if (flags == 0)
    {
        ExitNow();
    }

    SuccessOrExit(error = aBuilder.AppendUint8(flags));

    if (mHasRam)
    {
        SuccessOrExit(error = AppendRamAndSlw(aBuilder, aFrameTimestamp, &mRadioAvailability, nullptr));
    }

    if (mHasClockAccuracy)
    {
        SuccessOrExit(error = AppendClockAccuracy(aBuilder, mClockAccuracy));
    }

    if (mHasChannel)
    {
        SuccessOrExit(error = aBuilder.AppendUint8(mChannel));
    }

exit:
    return error;
}

//---------------------------------------------------------------------------------------------------------------------
// LinkResponseCommand

bool LinkResponseCommand::Info::IsValid(void) const
{
    bool valid = false;

    if (mHasRam && mHasSlw && mRadioAvailability.IsSpecified() && mListenSchedule.IsSpecified())
    {
        VerifyOrExit(mRadioAvailability.IsSlotGridAlignedWith(mListenSchedule));
    }

    valid = true;

exit:
    return valid;
}

Error LinkResponseCommand::Info::ParseFrom(const FrameData &aPayloadData, Radio::Time64 aFrameTimestamp)
{
    Error     error;
    FrameData payloadData = aPayloadData;
    uint8_t   flags;

    Clear();

    SuccessOrExit(error = ParseCommandHeader(kSubCmdLinkResponse, payloadData));
    SuccessOrExit(error = payloadData.ReadUint<kBigEndian>(mEchoedFrameCounter));

    if (payloadData.ReadUint8(flags) != kErrorNone)
    {
        // Omitted flags byte indicates all flags are zero.
        ExitNow();
    }

    mHasRam = ((flags & kFlagRam) != 0);
    mHasSlw = ((flags & kFlagSlw) != 0);

    SuccessOrExit(error = ParseRamAndSlw(payloadData, aFrameTimestamp, mHasRam ? &mRadioAvailability : nullptr,
                                         mHasSlw ? &mListenSchedule : nullptr));

    if (flags & kFlagClockAccuracy)
    {
        SuccessOrExit(error = ParseClockAccuracy(payloadData, mClockAccuracy));
        mHasClockAccuracy = true;
    }

    if (flags & kFlagSupervisionInterval)
    {
        SuccessOrExit(error = payloadData.ReadUint8(mSupervisionInterval));
        mHasSupervisionInterval = true;
    }

exit:
    return error;
}

Error LinkResponseCommand::Info::PrepareIn(FrameBuilder &aBuilder, Radio::Time64 aFrameTimestamp)
{
    Error   error;
    uint8_t flags;

    SuccessOrExit(error = AppendCommandHeader(kSubCmdLinkResponse, aBuilder));

    SuccessOrExit(error = aBuilder.AppendUint<kBigEndian>(mEchoedFrameCounter));

    flags = 0;
    flags |= (mHasRam ? kFlagRam : 0);
    flags |= (mHasSlw ? kFlagSlw : 0);
    flags |= (mHasClockAccuracy ? kFlagClockAccuracy : 0);
    flags |= (mHasSupervisionInterval ? kFlagSupervisionInterval : 0);

    if (flags == 0)
    {
        ExitNow();
    }

    SuccessOrExit(error = aBuilder.AppendUint8(flags));

    SuccessOrExit(error = AppendRamAndSlw(aBuilder, aFrameTimestamp, mHasRam ? &mRadioAvailability : nullptr,
                                          mHasSlw ? &mListenSchedule : nullptr));

    if (mHasClockAccuracy)
    {
        SuccessOrExit(error = AppendClockAccuracy(aBuilder, mClockAccuracy));
    }

    if (mHasSupervisionInterval)
    {
        SuccessOrExit(error = aBuilder.AppendUint8(mSupervisionInterval));
    }

exit:
    return error;
}

//---------------------------------------------------------------------------------------------------------------------
// LinkAcceptCommand

Error LinkAcceptCommand::Info::ParseFrom(const FrameData &aPayloadData, Radio::Time64 aFrameTimestamp)
{
    Error     error;
    FrameData payloadData = aPayloadData;
    uint8_t   flags;

    Clear();

    SuccessOrExit(error = ParseCommandHeader(kSubCmdLinkAccept, payloadData));

    if (payloadData.ReadUint8(flags) != kErrorNone)
    {
        // Omitted flags byte indicates all flags are zero.
        ExitNow();
    }

    if (flags & kFlagSlw)
    {
        SuccessOrExit(error = ParseRamAndSlw(payloadData, aFrameTimestamp, nullptr, &mListenSchedule));
        mHasSlw = true;
    }

    if (flags & kFlagSupervisionInterval)
    {
        SuccessOrExit(error = payloadData.ReadUint8(mSupervisionInterval));
        mHasSupervisionInterval = true;
    }

exit:
    return error;
}

Error LinkAcceptCommand::Info::PrepareIn(FrameBuilder &aBuilder, Radio::Time64 aFrameTimestamp)
{
    Error   error;
    uint8_t flags;

    SuccessOrExit(error = AppendCommandHeader(kSubCmdLinkAccept, aBuilder));

    flags = 0;
    flags |= (mHasSlw ? kFlagSlw : 0);
    flags |= (mHasSupervisionInterval ? kFlagSupervisionInterval : 0);

    if (flags == 0)
    {
        ExitNow();
    }

    SuccessOrExit(error = aBuilder.AppendUint8(flags));

    if (mHasSlw)
    {
        SuccessOrExit(error = AppendRamAndSlw(aBuilder, aFrameTimestamp, nullptr, &mListenSchedule));
    }

    if (mHasSupervisionInterval)
    {
        SuccessOrExit(error = aBuilder.AppendUint8(mSupervisionInterval));
    }

exit:
    return error;
}

//---------------------------------------------------------------------------------------------------------------------
// LinkUpdateCommand

bool LinkUpdateCommand::Info::IsValid(void) const
{
    bool valid = false;

    if (mHasRam && mHasSlw && mRadioAvailability.IsSpecified() && mListenSchedule.IsSpecified())
    {
        VerifyOrExit(mRadioAvailability.IsSlotGridAlignedWith(mListenSchedule));
    }

    if (mHasChannel)
    {
        VerifyOrExit(Radio::IsChannelValid(mChannel));
    }

    valid = true;

exit:
    return valid;
}

Error LinkUpdateCommand::Info::ParseFrom(const FrameData &aPayloadData, Radio::Time64 aFrameTimestamp)
{
    Error     error;
    FrameData payloadData = aPayloadData;
    uint8_t   flags;

    Clear();

    SuccessOrExit(error = ParseCommandHeader(kSubCmdLinkUpdate, payloadData));

    if (payloadData.ReadUint8(flags) != kErrorNone)
    {
        // Omitted flags byte indicates all flags are zero.
        ExitNow();
    }

    mHasRam = ((flags & kFlagRam) != 0);
    mHasSlw = ((flags & kFlagSlw) != 0);

    SuccessOrExit(error = ParseRamAndSlw(payloadData, aFrameTimestamp, mHasRam ? &mRadioAvailability : nullptr,
                                         mHasSlw ? &mListenSchedule : nullptr));

    if (flags & kFlagClockAccuracy)
    {
        SuccessOrExit(error = ParseClockAccuracy(payloadData, mClockAccuracy));
        mHasClockAccuracy = true;
    }

    if (flags & kFlagSupervisionInterval)
    {
        SuccessOrExit(error = payloadData.ReadUint8(mSupervisionInterval));
        mHasSupervisionInterval = true;
    }

    if (flags & kFlagChannel)
    {
        SuccessOrExit(error = payloadData.ReadUint8(mChannel));
        mHasChannel = true;
    }

exit:
    return error;
}

Error LinkUpdateCommand::Info::PrepareIn(FrameBuilder &aBuilder, Radio::Time64 aFrameTimestamp)
{
    Error   error;
    uint8_t flags;

    SuccessOrExit(error = AppendCommandHeader(kSubCmdLinkUpdate, aBuilder));

    flags = 0;
    flags |= (mHasRam ? kFlagRam : 0);
    flags |= (mHasSlw ? kFlagSlw : 0);
    flags |= (mHasClockAccuracy ? kFlagClockAccuracy : 0);
    flags |= (mHasSupervisionInterval ? kFlagSupervisionInterval : 0);
    flags |= (mHasChannel ? kFlagChannel : 0);

    if (flags == 0)
    {
        ExitNow();
    }

    SuccessOrExit(error = aBuilder.AppendUint8(flags));

    SuccessOrExit(error = AppendRamAndSlw(aBuilder, aFrameTimestamp, mHasRam ? &mRadioAvailability : nullptr,
                                          mHasSlw ? &mListenSchedule : nullptr));

    if (mHasClockAccuracy)
    {
        SuccessOrExit(error = AppendClockAccuracy(aBuilder, mClockAccuracy));
    }

    if (mHasSupervisionInterval)
    {
        SuccessOrExit(error = aBuilder.AppendUint8(mSupervisionInterval));
    }

    if (mHasChannel)
    {
        SuccessOrExit(error = aBuilder.AppendUint8(mChannel));
    }

exit:
    return error;
}

} // namespace ThreadDirect
} // namespace ot

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE
