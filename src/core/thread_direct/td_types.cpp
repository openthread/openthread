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
 *   This file includes implementation of Thread Direct.
 */

#include "td_types.hpp"

#include "instance/instance.hpp"

#if OT_CONFIG_THREAD_DIRECT_ENABLE

namespace ot {
namespace ThreadDirect {

//---------------------------------------------------------------------------------------------------------------------
// KeyId

Error KeyId::ReadFrom(const Mac::Frame::ParseInfo &aFrameInfo)
{
    static_assert(kSize == Mac::Frame::kKeySourceSizeMode2 + sizeof(uint8_t), "KeyId::kSize is invalid");

    Error error = kErrorParse;

    VerifyOrExit(aFrameInfo.mParsedSecurityHeader);
    VerifyOrExit(aFrameInfo.mIsSecurityEnabled);
    VerifyOrExit(aFrameInfo.mKeyIdMode == Mac::Frame::kKeyIdMode2);

    memcpy(m8, aFrameInfo.mKeySource.GetBytes(), Mac::Frame::kKeySourceSizeMode2);
    m8[Mac::Frame::kKeySourceSizeMode2] = aFrameInfo.mKeyIndex;

    error = kErrorNone;

exit:
    return error;
}

void KeyId::WriteTo(Mac::TxFrame::ParseInfo &aFrameInfo) const
{
    static_assert(kSize == Mac::Frame::kKeySourceSizeMode2 + sizeof(uint8_t), "KeyId::kSize is invalid");

    VerifyOrExit(aFrameInfo.mParsedSecurityHeader);
    VerifyOrExit(aFrameInfo.mKeyIdMode == Mac::Frame::kKeyIdMode2);

    aFrameInfo.WriteKeySource(m8);
    aFrameInfo.WriteKeyIndex(m8[Mac::Frame::kKeySourceSizeMode2]);

exit:
    return;
}

KeyId::InfoString KeyId::ToString(void) const
{
    InfoString string;

    string.AppendHexBytes(GetBytes(), kSize);
    return string;
}

//---------------------------------------------------------------------------------------------------------------------
// Key

void Key::Init(Instance &aInstance, const KeyId &aId, uint32_t aFrameCounter)
{
    InstanceLocatorInit::Init(aInstance);

    mId = aId;
    SetFrameCounters(aFrameCounter);
    mPeers.Init(aInstance);
}

void Key::Deinit(void)
{
    mKeyMaterial.Clear();
    mPeers.Clear();
}

Error Key::FinalizeTxFrame(Mac::TxFrame &aFrame)
{
    Error                   error = kErrorNone;
    Mac::TxFrame::ParseInfo frameInfo;

    VerifyOrExit(!IsFrameCounterExhausted(), error = kErrorFailed);

    SuccessOrExit(error = frameInfo.ParseFrom(aFrame, Mac::Frame::kParseFully));
    VerifyOrExit(frameInfo.mParsedSecurityHeader && frameInfo.mIsSecurityEnabled &&
                     (frameInfo.mKeyIdMode == Mac::Frame::kKeyIdMode2),
                 error = kErrorParse);

    if (frameInfo.mIsSeqNumPresent)
    {
        frameInfo.WriteSequenceNum(Get<Mac::SeqNumAssigner>().GetNext());
    }

    mId.WriteTo(frameInfo);
    frameInfo.WriteFrameCounter(mFrameCounter);
    IncrementFrameCounter();

    frameInfo.SetAesKey(mKeyMaterial);
    frameInfo.ProcessTransmitAesCcm(Get<Mac::SubMac>().GetExtAddress());
    frameInfo.ClearAesKey();

exit:
    return error;
}

void Key::SetFrameCounters(uint32_t aFrameCounter)
{
    mFrameCounter      = aFrameCounter;
    mSavedFrameCounter = aFrameCounter;
}

void Key::IncrementFrameCounter(void)
{
    if (mFrameCounter != NumericLimits<uint32_t>::kMax)
    {
        mFrameCounter++;
    }

    if (ShouldUpdateSavedFrameCounter())
    {
        Get<KeyManager>().PostStoreTask();
    }
}

bool Key::ShouldUpdateSavedFrameCounter(void) const
{
    return (mFrameCounter >= mSavedFrameCounter) && (mSavedFrameCounter != NumericLimits<uint32_t>::kMax);
}

uint32_t Key::UpdateSavedFrameCounter(void)
{
    mSavedFrameCounter = AddSafely(mFrameCounter, kStoredCounterAhead);

    return mSavedFrameCounter;
}

//---------------------------------------------------------------------------------------------------------------------
// TimeWindow

void TimeWindow::TruncateAt(Radio::Time64 aEndTime)
{
    if (aEndTime <= mStartTime)
    {
        mDuration = 0;
    }
    else if (aEndTime - mStartTime < mDuration)
    {
        mDuration = static_cast<uint32_t>(aEndTime - mStartTime);
    }
}

//---------------------------------------------------------------------------------------------------------------------
// SlotGrid

Error SlotGrid::SyncToStrideBoundary(Radio::Time64 aStrideBoundary, uint32_t aMaxDrift)
{
    Error    error = kErrorInvalidArgs;
    SlotInfo slotInfo;
    uint32_t distToNext;
    uint32_t distToPrev;

    DetermineSlot(kSlotContaining, aStrideBoundary, kStrideSlots, slotInfo);

    distToNext =
        slotInfo.mWindow.GetDuration() + SlotsToUsec(kStrideSlots - 1 - static_cast<uint16_t>(slotInfo.mIndex));
    distToPrev = kStrideDuration - distToNext;

    if (distToPrev <= distToNext)
    {
        VerifyOrExit(distToPrev <= aMaxDrift);
        VerifyOrExit(CanAddSafely<uint64_t>(mStartTime, distToPrev));
        mStartTime += distToPrev;
    }
    else
    {
        VerifyOrExit(distToNext <= aMaxDrift);
        VerifyOrExit(mStartTime >= distToNext);
        mStartTime -= distToNext;
    }

    error = kErrorNone;

exit:
    return error;
}

bool SlotGrid::IsSlotGridAlignedWith(const SlotGrid &aOther) const
{
    return (AbsDiff(mStartTime, aOther.mStartTime) % kSlotDuration) == 0;
}

bool SlotGrid::IsStrideAlignedWith(const SlotGrid &aOther) const
{
    return (AbsDiff(mStartTime, aOther.mStartTime) % kStrideDuration) == 0;
}

void SlotGrid::DetermineSlot(SlotMode aMode, Radio::Time64 aTime, uint32_t aPeriod, SlotInfo &aSlotInfo) const
{
    // Determines the slot within the time-slot grid relative to `aTime` for a
    // repeating period of `aPeriod` base slots, and populates `aSlotInfo` with
    // the slot index (always modulo `aPeriod`, in `[0, aPeriod - 1]`) and its
    // `mWindow`:
    //
    // - `kSlotContaining`: Finds the slot containing `aTime`, with
    //   `aSlotInfo.mWindow` set to the remaining interval within that slot
    //   (`[aTime, slotEnd)`).
    // - `kNextSlotAtOrAfter`: Finds the closest full slot starting at or after
    //   `aTime` (if `aTime` is not already aligned to a slot boundary, advances
    //   to the next full slot starting after `aTime`).
    //
    // Caller MUST ensure `aPeriod > 0`.

    bool     isBeforeStartTime = (aTime < mStartTime);
    uint64_t diff;
    uint32_t offsetInSlot;

    // Each slot is a half-open interval `[start, start + kSlotDuration)`.
    // When `aTime < mStartTime`, the slot immediately before `mStartTime`
    // covers `[mStartTime - kSlotDuration, mStartTime - 1]`, so we measure
    // backwards from `mStartTime - 1`.

    diff = isBeforeStartTime ? (mStartTime - 1 - aTime) : (aTime - mStartTime);

    aSlotInfo.mIndex = static_cast<uint32_t>((diff / kSlotDuration) % aPeriod);
    offsetInSlot     = static_cast<uint32_t>(diff % kSlotDuration);

    if (isBeforeStartTime)
    {
        // Map the backward slot offset (`0` for the slot right before
        // `mStartTime`) to the corresponding slot index from the end.

        aSlotInfo.mIndex = aPeriod - 1 - aSlotInfo.mIndex;
        aSlotInfo.mWindow.Init(aTime, offsetInSlot + 1);
    }
    else
    {
        aSlotInfo.mWindow.Init(aTime, kSlotDuration - offsetInSlot);
    }

    if ((aMode == kNextSlotAtOrAfter) && (aSlotInfo.mWindow.GetDuration() < kSlotDuration))
    {
        AdvanceToNextSlot(aPeriod, aSlotInfo);
    }
}

void SlotGrid::AdvanceToNextSlot(uint32_t aPeriod, SlotInfo &aSlotInfo) const
{
    aSlotInfo.mIndex++;

    if (aSlotInfo.mIndex >= aPeriod)
    {
        aSlotInfo.mIndex = 0;
    }

    aSlotInfo.mWindow.Init(aSlotInfo.mWindow.GetEndTime(), kSlotDuration);
}

uint16_t SlotGrid::RebaseToStride(Radio::Time64 aTime, uint16_t aPeriod)
{
    // Rebases `mStartTime` to the closest stride boundary (an exact multiple
    // of `kStrideDuration` from the current `mStartTime`) at or after `aTime`,
    // and returns the corresponding base slot index modulo `aPeriod`.
    //
    // Caller MUST ensure `aPeriod > 0`.

    SlotInfo slotInfo;
    uint16_t strideRem;

    // Using `aPeriod * kStrideSlots` as the combined period lets a single
    // `DetermineSlot()` call yield an index that is exact modulo both
    // `kStrideSlots` (16) and `aPeriod`.

    DetermineSlot(kNextSlotAtOrAfter, aTime, static_cast<uint32_t>(aPeriod) * kStrideSlots, slotInfo);

    mStartTime = slotInfo.mWindow.GetStartTime();
    strideRem  = static_cast<uint16_t>(slotInfo.mIndex % kStrideSlots);

    if (strideRem != 0)
    {
        uint16_t extraSlots = kStrideSlots - strideRem;

        mStartTime += SlotsToUsec(extraSlots);
        slotInfo.mIndex += extraSlots;
    }

    return static_cast<uint16_t>(slotInfo.mIndex % aPeriod);
}

//---------------------------------------------------------------------------------------------------------------------
// RadioAvailability

uint32_t RadioAvailability::SlotDurationToUsec(SlotDuration aSlotDuration)
{
    uint32_t dur = kSlotDuration;

    switch (aSlotDuration)
    {
    case kSlotDuration625Usec:
        break;
    case kSlotDuration1250Usec:
        dur = 2 * kSlotDuration;
        break;
    }

    return dur;
}

bool RadioAvailability::IsSlotDurationValid(uint32_t aRawSlotDuration)
{
    bool valid = true;

    switch (aRawSlotDuration)
    {
    case kSlotDuration625Usec:
    case kSlotDuration1250Usec:
        break;
    default:
        valid = false;
    }

    return valid;
}

Error RadioAvailability::Init(Radio::Time64  aStartTime,
                              SlotDuration   aSlotDuration,
                              uint8_t        aBitLength,
                              const uint8_t *aBitmap)
{
    Error error = kErrorNone;

    if (aBitLength == 0)
    {
        Clear();
        ExitNow();
    }

    VerifyOrExit(IsSlotDurationValid(aSlotDuration), error = kErrorInvalidArgs);
    VerifyOrExit(static_cast<uint32_t>(aBitLength) * SlotDurationToUsec(aSlotDuration) <= kMaxDuration,
                 error = kErrorInvalidArgs);

    Clear();
    SlotGrid::Init(aStartTime);
    mBitLength    = aBitLength;
    mSlotDuration = aSlotDuration;
    memcpy(mBitmap, aBitmap, BytesForBitSize(aBitLength));
    ClearTrailingBits(mBitmap, aBitLength);

exit:
    return error;
}

bool RadioAvailability::GetBit(uint8_t aBitIndex, const uint8_t (&aBitmap)[kMaxBitmapSize])
{
    uint8_t bitFlag = (0x80 >> (aBitIndex % kBitsPerByte));

    return (aBitmap[aBitIndex / kBitsPerByte] & bitFlag);
}

uint8_t RadioAvailability::BaseSlotToBitIndex(uint32_t aBaseSlotIndex) const
{
    return static_cast<uint8_t>(aBaseSlotIndex / GetSlotFactor());
}

uint8_t RadioAvailability::DetermineBitIndex(Radio::Time64 aTime) const
{
    SlotInfo slotInfo;

    DetermineSlot(kSlotContaining, aTime, GetTotalBaseSlots(), slotInfo);

    return BaseSlotToBitIndex(slotInfo.mIndex);
}

bool RadioAvailability::IsAvailableAt(Radio::Time64 aTime) const
{
    bool isAvailable = true;

    VerifyOrExit(IsSpecified());
    isAvailable = IsAvailable(DetermineBitIndex(aTime));

exit:
    return isAvailable;
}

bool RadioAvailability::IsAvailableIn(const TimeWindow &aWindow) const
{
    bool          isAvailable = false;
    Radio::Time64 endTime     = aWindow.GetEndTime();
    uint16_t      totalSlots;
    SlotInfo      slotInfo;

    VerifyOrExit(IsSpecified(), isAvailable = true);

    totalSlots = GetTotalBaseSlots();

    DetermineSlot(kSlotContaining, aWindow.GetStartTime(), totalSlots, slotInfo);
    VerifyOrExit(IsAvailable(BaseSlotToBitIndex(slotInfo.mIndex)));

    for (uint16_t count = 1; (count < totalSlots) && (slotInfo.mWindow.GetEndTime() < endTime); count++)
    {
        AdvanceToNextSlot(totalSlots, slotInfo);
        VerifyOrExit(IsAvailable(BaseSlotToBitIndex(slotInfo.mIndex)));
    }

    isAvailable = true;

exit:
    return isAvailable;
}

Error RadioAvailability::FindNextAvailableWindow(Radio::Time64 aTime, TimeWindow &aWindow) const
{
    Error    error = kErrorNone;
    uint16_t totalSlots;
    SlotInfo slotInfo;

    if (!IsSpecified())
    {
        aWindow.Init(aTime, TimeWindow::kMaxDuration);
        ExitNow();
    }

    totalSlots = GetTotalBaseSlots();

    DetermineSlot(kSlotContaining, aTime, totalSlots, slotInfo);

    if (!IsAvailable(BaseSlotToBitIndex(slotInfo.mIndex)))
    {
        error = kErrorNotFound;

        for (uint16_t count = 1; count < totalSlots; count++)
        {
            AdvanceToNextSlot(totalSlots, slotInfo);

            if (IsAvailable(BaseSlotToBitIndex(slotInfo.mIndex)))
            {
                error = kErrorNone;
                break;
            }
        }

        SuccessOrExit(error);
    }

    aWindow = slotInfo.mWindow;

    for (uint16_t count = 1; count < totalSlots; count++)
    {
        AdvanceToNextSlot(totalSlots, slotInfo);
        VerifyOrExit(IsAvailable(BaseSlotToBitIndex(slotInfo.mIndex)));
        aWindow.ExtendDuration(slotInfo.mWindow.GetDuration());
    }

    aWindow.SetUnbounded();

exit:
    return error;
}

RadioAvailability::CompareResult RadioAvailability::Compare(const RadioAvailability &aOther) const
{
    CompareResult result = kMatch;
    uint8_t       bitIndex;

    if (!IsSpecified() || !aOther.IsSpecified())
    {
        VerifyOrExit(IsSpecified() == aOther.IsSpecified(), result = kMismatchUnspecified);
        ExitNow();
    }

    VerifyOrExit(mSlotDuration == aOther.mSlotDuration, result = kMismatchSlotDuration);
    VerifyOrExit(mBitLength == aOther.mBitLength, result = kMismatchPeriod);
    VerifyOrExit((AbsDiff(mStartTime, aOther.mStartTime) % GetSlotDurationInUsec()) == 0, result = kMismatchAlignment);

    bitIndex = DetermineBitIndex(aOther.mStartTime);

    for (uint8_t i = 0; i < mBitLength; i++)
    {
        VerifyOrExit(IsAvailable(bitIndex) == aOther.IsAvailable(i), result = kMismatchPattern);
        bitIndex = (bitIndex + 1) % mBitLength;
    }

exit:
    return result;
}

void RadioAvailability::RebaseStartTime(Radio::Time64 aTime)
{
    uint8_t bitIndex;

    VerifyOrExit(IsSpecified());

    // `kStrideSlots` (16) is a multiple of both 1 and 2, so rebasing by an
    // exact stride always lands on a full RAM slot boundary.

    bitIndex = BaseSlotToBitIndex(RebaseToStride(aTime, GetTotalBaseSlots()));

    if (bitIndex != 0)
    {
        RotateBitmask(mBitmap, mBitLength, mBitLength - bitIndex);
    }

exit:
    return;
}

void RadioAvailability::CopyTo(Info &aInfo) const
{
    ClearAllBytes(aInfo);
    VerifyOrExit(IsSpecified());

    aInfo.mStartTime    = mStartTime;
    aInfo.mSlotDuration = MapEnum(GetSlotDuration());
    aInfo.mNumSlots     = mBitLength;
    memcpy(aInfo.mBitmap, mBitmap, BytesForBitSize(mBitLength));

exit:
    return;
}

//---------------------------------------------------------------------------------------------------------------------
// ListenSchedule

Error ListenSchedule::Init(Radio::Time64 aStartTime,
                           uint16_t      aPeriod,
                           uint16_t      aPhase,
                           uint8_t       aMinDuration,
                           uint8_t       aExtendedDuration)
{
    Error error = kErrorNone;

    if (aPeriod == 0)
    {
        Clear();
        ExitNow();
    }

    VerifyOrExit(IsValueInRange<uint8_t>(aMinDuration, 1, kMaxMinDuration), error = kErrorInvalidArgs);
    VerifyOrExit(aExtendedDuration <= kMaxExtendedDuration, error = kErrorInvalidArgs);

    SlotGrid::Init(aStartTime);
    mPeriod           = aPeriod;
    mPhase            = aPhase % aPeriod;
    mMinDuration      = aMinDuration;
    mExtendedDuration = aExtendedDuration;

exit:
    return error;
}

Error ListenSchedule::Init(const Info &aInfo)
{
    return Init(aInfo.mStartTime, aInfo.mPeriod, aInfo.mPhase, aInfo.mMinDuration, aInfo.mExtendedDuration);
}

uint32_t ListenSchedule::DetermineListenDuration(void) const
{
    return (mExtendedDuration == 0) ? TimeWindow::kMaxDuration : SlotsToUsec(mMinDuration + mExtendedDuration);
}

uint16_t ListenSchedule::SlotsUntilPhase(uint16_t aSlotIndex) const
{
    // Returns the number of slots forward (modulo `mPeriod`) from `aSlotIndex`
    // to the active listen window phase `mPhase`. Caller MUST ensure
    // `aSlotIndex < mPeriod`.

    return (mPhase >= aSlotIndex) ? (mPhase - aSlotIndex) : (mPeriod - aSlotIndex + mPhase);
}

void ListenSchedule::FindNextListenWindow(Radio::Time64 aTime, TimeWindow &aWindow) const
{
    SlotInfo      slotInfo;
    Radio::Time64 startTime;

    if (!IsSpecified())
    {
        aWindow.Init(aTime, TimeWindow::kMaxDuration);
        ExitNow();
    }

    DetermineSlot(kNextSlotAtOrAfter, aTime, mPeriod, slotInfo);

    startTime = AddSafely<uint64_t>(slotInfo.mWindow.GetStartTime(),
                                    SlotsToUsec(SlotsUntilPhase(static_cast<uint16_t>(slotInfo.mIndex))));
    aWindow.Init(startTime, DetermineListenDuration());

exit:
    return;
}

void ListenSchedule::RebaseStartTime(Radio::Time64 aTime)
{
    VerifyOrExit(IsSpecified());

    mPhase = SlotsUntilPhase(RebaseToStride(aTime, mPeriod));

exit:
    return;
}

Error ListenSchedule::RebaseTo(const RadioAvailability &aRadioAvailability)
{
    Error    error = kErrorNone;
    SlotInfo slotInfo;

    VerifyOrExit(IsSpecified() && aRadioAvailability.IsSpecified());
    VerifyOrExit(IsSlotGridAlignedWith(aRadioAvailability), error = kErrorInvalidArgs);

    DetermineSlot(kSlotContaining, aRadioAvailability.GetStartTime(), mPeriod, slotInfo);
    mStartTime = aRadioAvailability.GetStartTime();
    mPhase     = SlotsUntilPhase(static_cast<uint16_t>(slotInfo.mIndex));

exit:
    return error;
}

void ListenSchedule::CopyTo(Info &aInfo) const
{
    ClearAllBytes(aInfo);
    VerifyOrExit(IsSpecified());

    aInfo.mStartTime        = mStartTime;
    aInfo.mPeriod           = mPeriod;
    aInfo.mPhase            = mPhase;
    aInfo.mMinDuration      = mMinDuration;
    aInfo.mExtendedDuration = mExtendedDuration;

exit:
    return;
}

} // namespace ThreadDirect
} // namespace ot

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE
