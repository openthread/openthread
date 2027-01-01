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
 *   This file includes definitions for Thread Direct related types.
 */

#ifndef OT_CORE_THREAD_DIRECT_TD_TYPES_HPP_
#define OT_CORE_THREAD_DIRECT_TD_TYPES_HPP_

#include "openthread-core-config.h"

#include <openthread/thread_direct.h>
#include <openthread/thread_direct_listener.h>
#include <openthread/platform/radio.h>

#include "common/as_core_type.hpp"
#include "common/bit_utils.hpp"
#include "common/clearable.hpp"
#include "common/equatable.hpp"
#include "common/error.hpp"
#include "common/heap_allocatable.hpp"
#include "common/linked_list.hpp"
#include "common/locator.hpp"
#include "common/non_copyable.hpp"
#include "common/num_utils.hpp"
#include "common/numeric_limits.hpp"
#include "mac/mac_frame.hpp"
#include "mac/mac_types.hpp"
#include "thread_direct/td_peer.hpp"

//----------------------------------------------------------------------------------------------------------------------

#if OT_CONFIG_THREAD_DIRECT_ENABLE

struct otThreadDirectKey
{
};

namespace ot {

class Settings;

namespace ThreadDirect {

class LocalRadioAvailability;

/**
 * Type alias for a cryptographic key reference (`otCryptoKeyRef`).
 */
typedef Mac::KeyRef KeyRef;

/**
 * Type alias for a literal 16-byte MAC key.
 */
typedef Mac::Key LiteralKey;

/**
 * Type alias for Thread Direct key material (literal key or key reference).
 */
typedef Mac::KeyMaterial KeyMaterial;

/**
 * Represents a Thread Direct Key ID.
 */
OT_TOOL_PACKED_BEGIN
class KeyId : public otThreadDirectKeyId, public Equatable<KeyId>
{
public:
    static constexpr uint16_t kSize = OT_THREAD_DIRECT_KEY_ID_SIZE; ///< Size of a Thread Direct Key ID in bytes.

    static constexpr uint16_t kInfoStringSize = 2 * kSize + 1; ///< Max chars for the info string (`ToString()`).

    /**
     * Defines the fixed-length `String` object returned from `ToString()`.
     */
    typedef String<kInfoStringSize> InfoString;

    /**
     * Gets the Key ID bytes.
     *
     * @returns A pointer to the Key ID byte array of `kSize` bytes.
     */
    const uint8_t *GetBytes(void) const { return m8; }

    /**
     * Reads and populates the Key ID from a given parsed MAC frame header.
     *
     * @param[in] aFrameInfo  The parsed MAC frame info to read the Key ID from.
     *
     * @retval kErrorNone   Successfully read the Key ID from @p aFrameInfo.
     * @retval kErrorParse  The frame does not have a valid Mode 2 security header.
     */
    Error ReadFrom(const Mac::Frame::ParseInfo &aFrameInfo);

    /**
     * Writes the Key ID (Mode 2 Key Source and Key Index) into a given parsed MAC transmit frame header.
     *
     * @param[in,out] aFrameInfo  The parsed MAC transmit frame info to write the Key ID into.
     */
    void WriteTo(Mac::TxFrame::ParseInfo &aFrameInfo) const;

    /**
     * Converts the Key ID to a hex string.
     *
     * @returns An `InfoString` representing the Key ID in hex format.
     */
    InfoString ToString(void) const;

} OT_TOOL_PACKED_END;

class KeyManager;
class UnitTester;

/**
 * Represents a registered Thread Direct key entry.
 */
class Key : public otThreadDirectKey,
            public InstanceLocatorInit,
            public LinkedListEntry<Key>,
#if OPENTHREAD_CONFIG_TD_KEY_LIST_USE_HEAP_ENABLE
            public Heap::Allocatable<Key>,
#endif
            private NonCopyable
{
    friend class KeyManager;
    friend class LinkedListEntry<Key>;
    friend class LinkedList<Key>;
    friend class UnitTester;
    friend class ot::Settings;

public:
    /**
     * Gets the key material associated with the Thread Direct key.
     *
     * @returns A reference to the `KeyMaterial`.
     */
    const KeyMaterial &GetKeyMaterial(void) const { return mKeyMaterial; }

    /**
     * Gets the Key ID associated with the Thread Direct key.
     *
     * @returns A reference to the `KeyId`.
     */
    const KeyId &GetId(void) const { return mId; }

    /**
     * Indicates whether the Thread Direct key has a given Key ID.
     *
     * @param[in] aId  The Key ID to check against.
     *
     * @retval TRUE   If the key's ID matches @p aId.
     * @retval FALSE  If the key's ID does not match @p aId.
     */
    bool HasId(const KeyId &aId) const { return mId == aId; }

    /**
     * Gets the current MAC security frame counter associated with the Thread Direct key.
     *
     * @returns The current MAC security frame counter.
     */
    uint32_t GetFrameCounter(void) const { return mFrameCounter; }

    /**
     * Indicates whether the MAC security frame counter is exhausted.
     *
     * @retval TRUE   The frame counter is exhausted and cannot be used to encrypt new frames.
     * @retval FALSE  The frame counter is valid and can be used to encrypt new frames.
     */
    bool IsFrameCounterExhausted(void) const { return mFrameCounter == NumericLimits<uint32_t>::kMax; }

    /**
     * Finalizes a Thread Direct TX frame by assigning its sequence number (if present), writing this key's Key ID and
     * frame counter, incrementing the frame counter, and performing AES-CCM encryption.
     *
     * @param[in,out] aFrame  The `Mac::TxFrame` to finalize and encrypt.
     *
     * @retval kErrorNone    Successfully finalized and encrypted @p aFrame.
     * @retval kErrorFailed  The key's frame counter is exhausted.
     * @retval kErrorParse   Failed to parse @p aFrame or @p aFrame does not have a Mode 2 security header.
     */
    Error FinalizeTxFrame(Mac::TxFrame &aFrame);

    /**
     * Gets the list of tracked peers associated with the Thread Direct key.
     *
     * @returns A reference to the `PeerList`.
     */
    PeerList &GetPeers(void) { return mPeers; }

    /**
     * Gets the list of tracked peers associated with the Thread Direct key.
     *
     * @returns A constant reference to the `PeerList`.
     */
    const PeerList &GetPeers(void) const { return mPeers; }

private:
    static constexpr uint32_t kStoredCounterAhead = OPENTHREAD_CONFIG_TD_FRAME_COUNTER_AHEAD;

    void Init(Instance &aInstance, const KeyId &aId, uint32_t aFrameCounter);
    void Deinit(void);
    void SetKeyMaterial(const KeyMaterial &aKeyMaterial) { mKeyMaterial = aKeyMaterial; }
#if !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    void SetKeyMaterial(const LiteralKey &aLiteralKey) { mKeyMaterial.SetKey(aLiteralKey); }
#else
    void SetKeyMaterial(KeyRef aKeyRef) { mKeyMaterial.SetKeyRef(aKeyRef); }
    void SetKeyRefToInvalid(void) { mKeyMaterial.SetKeyRefToInvalid(); }
    bool Matches(KeyRef aKeyRef) const { return mKeyMaterial.GetKeyRef() == aKeyRef; }
#endif
    bool Matches(const KeyMaterial &aKeyMaterial, const KeyId &aId) const
    {
        return (mKeyMaterial == aKeyMaterial) && HasId(aId);
    }

    void     IncrementFrameCounter(void);
    void     SetFrameCounters(uint32_t aFrameCounter);
    uint32_t GetSavedFrameCounter(void) const { return mSavedFrameCounter; }
    bool     ShouldUpdateSavedFrameCounter(void) const;
    uint32_t UpdateSavedFrameCounter(void);

    Key        *mNext;
    KeyMaterial mKeyMaterial;
    KeyId       mId;
    uint32_t    mFrameCounter;
    uint32_t    mSavedFrameCounter;
    PeerList    mPeers;
};

//- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

class RadioAvailability;

/**
 * Represents a time window (start time and duration).
 */
class TimeWindow : public Clearable<TimeWindow>
{
    friend class RadioAvailability;

public:
    static constexpr uint32_t kMaxDuration = NumericLimits<uint32_t>::kMax; ///< Maximum (unbounded) duration.

    /**
     * Initializes the `TimeWindow` as cleared (`GetStartTime() == 0`, `GetDuration() == 0`).
     */
    TimeWindow(void) { Clear(); }

    /**
     * Initializes the `TimeWindow` with a given start time and duration.
     *
     * @param[in] aStartTime  The start time in microseconds.
     * @param[in] aDuration   The duration in microseconds (`kMaxDuration` indicates unbounded).
     */
    void Init(Radio::Time64 aStartTime, uint32_t aDuration)
    {
        mStartTime = aStartTime;
        mDuration  = aDuration;
    }

    /**
     * Gets the start time of the window.
     *
     * @returns The start time of the window in microseconds.
     */
    Radio::Time64 GetStartTime(void) const { return mStartTime; }

    /**
     * Gets the duration of the window.
     *
     * @returns The duration of the window in microseconds (`kMaxDuration` if unbounded).
     */
    uint32_t GetDuration(void) const { return mDuration; }

    /**
     * Indicates whether the window is empty (`GetDuration() == 0`).
     *
     * @retval TRUE   If the window is empty.
     * @retval FALSE  If the window has a non-zero duration.
     */
    bool IsEmpty(void) const { return mDuration == 0; }

    /**
     * Indicates whether the window is unbounded (`GetDuration() == kMaxDuration`).
     *
     * @retval TRUE   If the window is unbounded.
     * @retval FALSE  If the window has a bounded duration.
     */
    bool IsUnbounded(void) const { return mDuration == kMaxDuration; }

    /**
     * Gets the end time of the window (`GetStartTime() + GetDuration()`).
     *
     * @returns The end time of the window in microseconds.
     */
    Radio::Time64 GetEndTime(void) const { return AddSafely<uint64_t>(mStartTime, mDuration); }

    /**
     * Indicates whether the window has started at or before a given time (`aTime >= GetStartTime()`).
     *
     * @param[in] aTime  The time in microseconds to check against.
     *
     * @retval TRUE   The window has started at or before @p aTime.
     * @retval FALSE  The window starts strictly after @p aTime.
     */
    bool HasStarted(Radio::Time64 aTime) const { return (aTime >= mStartTime); }

    /**
     * Indicates whether the window has ended at or before a given time (`aTime >= GetEndTime()`).
     *
     * @param[in] aTime  The time in microseconds to check against.
     *
     * @retval TRUE   The window has ended at or before @p aTime.
     * @retval FALSE  The window ends strictly after @p aTime.
     */
    bool HasEnded(Radio::Time64 aTime) const { return (aTime >= GetEndTime()); }

    /**
     * Advances the start time of the window by a given offset while keeping its duration unchanged.
     *
     * @param[in] aOffset  The offset in microseconds to add to `GetStartTime()`.
     */
    void AdvanceStartTime(uint64_t aOffset) { mStartTime = AddSafely<uint64_t>(mStartTime, aOffset); }

    /**
     * Truncates the window so that it does not extend beyond a given end time.
     *
     * If @p aEndTime is at or before `GetStartTime()`, the window becomes empty (`GetDuration() == 0`). If @p aEndTime
     * falls within the window, the duration is shortened so that `GetEndTime() == aEndTime`. Otherwise, the window is
     * left unchanged.
     *
     * @param[in] aEndTime  The maximum end time in microseconds.
     */
    void TruncateAt(Radio::Time64 aEndTime);

private:
    void ExtendDuration(uint32_t aDuration) { mDuration = AddSafely<uint32_t>(mDuration, aDuration); }
    void SetUnbounded(void) { mDuration = kMaxDuration; }

    Radio::Time64 mStartTime;
    uint32_t      mDuration;
};

/**
 * Represents a time-slot grid defined by a start (anchor) time with a fixed 625-microsecond base slot duration.
 */
class SlotGrid
{
public:
    static constexpr uint32_t kSlotDuration   = OT_THREAD_DIRECT_SLOT_DURATION_US; ///< Base slot duration in usec.
    static constexpr uint16_t kStrideSlots    = 16; ///< Anchor stride in base slots (10 msec).
    static constexpr uint32_t kStrideDuration = kStrideSlots * kSlotDuration; ///< Anchor stride in usec (10000 us).

    /**
     * Gets the start (anchor) time of the slot grid.
     *
     * @returns The start time in microseconds.
     */
    Radio::Time64 GetStartTime(void) const { return mStartTime; }

    /**
     * Converts a number of base slots to duration in microseconds.
     *
     * @param[in] aNumSlots  The number of base slots.
     *
     * @returns The duration in microseconds.
     */
    static constexpr uint32_t SlotsToUsec(uint16_t aNumSlots)
    {
        return static_cast<uint32_t>(aNumSlots) * kSlotDuration;
    }

    /**
     * Adjusts the slot grid's start time to synchronize with a given stride boundary enforcing a maximum allowed drift.
     *
     * Finds the closest stride boundary (an exact multiple of `kStrideDuration` from `mStartTime`) to
     * @p aStrideBoundary. If the absolute difference (drift) is within @p aMaxDrift, shifts `mStartTime` by the
     * signed drift so the grid aligns with @p aStrideBoundary while preserving slot indices. If an error is returned,
     * `mStartTime` remains unchanged.
     *
     * @param[in] aStrideBoundary  The target stride boundary time in microseconds.
     * @param[in] aMaxDrift        The maximum allowed drift in microseconds.
     *
     * @retval kErrorNone         Successfully synchronized the slot grid to @p aStrideBoundary.
     * @retval kErrorInvalidArgs  The drift exceeds @p aMaxDrift, or adjusting `mStartTime` would overflow/underflow.
     */
    Error SyncToStrideBoundary(Radio::Time64 aStrideBoundary, uint32_t aMaxDrift);

    /**
     * Indicates whether this slot grid is aligned with another `SlotGrid`.
     *
     * Two slot grids are aligned if the difference between their start times is an exact multiple of `kSlotDuration`.
     *
     * @param[in] aOther  The other `SlotGrid` to check alignment against.
     *
     * @retval TRUE   If the two slot grids have aligned slot boundaries.
     * @retval FALSE  If the two slot grids do not have aligned slot boundaries.
     */
    bool IsSlotGridAlignedWith(const SlotGrid &aOther) const;

    /**
     * Indicates whether this slot grid is stride-aligned with another `SlotGrid`.
     *
     * Two slot grids are stride-aligned if the difference between their start times is an exact multiple of
     * `kStrideDuration`.
     *
     * @param[in] aOther  The other `SlotGrid` to check stride alignment against.
     *
     * @retval TRUE   If the two slot grids have aligned stride boundaries.
     * @retval FALSE  If the two slot grids do not have aligned stride boundaries.
     */
    bool IsStrideAlignedWith(const SlotGrid &aOther) const;

protected:
    enum SlotMode : uint8_t // Used in `DetermineSlot()`.
    {
        kSlotContaining,
        kNextSlotAtOrAfter,
    };

    struct SlotInfo
    {
        uint32_t   mIndex;
        TimeWindow mWindow;
    };

    SlotGrid(void) = default;

    void Init(Radio::Time64 aStartTime) { mStartTime = aStartTime; }

    void     DetermineSlot(SlotMode aMode, Radio::Time64 aTime, uint32_t aPeriod, SlotInfo &aSlotInfo) const;
    void     AdvanceToNextSlot(uint32_t aPeriod, SlotInfo &aSlotInfo) const;
    uint16_t RebaseToStride(Radio::Time64 aTime, uint16_t aPeriod);

    Radio::Time64 mStartTime;
};

/**
 * Represents a periodic radio availability schedule bitmap.
 */
class RadioAvailability : public SlotGrid, public Clearable<RadioAvailability>
{
    friend class LocalRadioAvailability;

public:
    static constexpr uint32_t kMaxDuration = OT_RADIO_AVAILABILITY_MAX_DURATION_US; ///< Max schedule duration (usec).

    static constexpr uint8_t kMaxBitmapSize = OT_RADIO_AVAILABILITY_MAX_BITMAP_SIZE; ///< Max bitmap size in bytes.

    static constexpr uint8_t kMaxBitmapLength = kMaxBitmapSize * kBitsPerByte; ///< Max bitmap length in bits.

    /**
     * Represents information for a Radio Availability Mask (RAM).
     */
    typedef otThreadDirectRadioAvailability Info;

    /**
     * Defines the slot durations for a `RadioAvailability` schedule (`otRadioAvailabilitySlotDuration`).
     */
    enum SlotDuration : uint8_t
    {
        kSlotDuration625Usec  = OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US,  ///< 625 microseconds (1 base slot).
        kSlotDuration1250Usec = OT_RADIO_AVAILABILITY_SLOT_DURATION_1250_US, ///< 1250 microseconds (2 base slots).
    };

    /**
     * Converts a `SlotDuration` enumerator to its duration in microseconds.
     *
     * @param[in] aSlotDuration  The slot duration enumerator.
     *
     * @returns The slot duration in microseconds.
     */
    static uint32_t SlotDurationToUsec(SlotDuration aSlotDuration);

    /**
     * Indicates whether a raw slot duration value corresponds to a valid `SlotDuration` enumerator.
     *
     * @param[in] aRawSlotDuration  The raw slot duration value to check.
     *
     * @retval TRUE   If @p aRawSlotDuration is a valid `SlotDuration`.
     * @retval FALSE  If @p aRawSlotDuration is not a valid `SlotDuration`.
     */
    static bool IsSlotDurationValid(uint32_t aRawSlotDuration);

    /**
     * Represents the outcome of comparing two `RadioAvailability` schedules (see `Compare()`).
     */
    enum CompareResult : uint8_t
    {
        kMismatchUnspecified,  ///< One schedule is unspecified (always available) and the other is specified.
        kMismatchSlotDuration, ///< Schedules use different slot durations.
        kMismatchPeriod,       ///< Schedules have different periods (bitmap lengths).
        kMismatchAlignment,    ///< Slot times are not aligned (start time diff is not a multiple of slot duration).
        kMismatchPattern,      ///< Schedules are aligned with the same period, but their shifted bit patterns differ.
        kMatch,                ///< Schedules fully match (same effective availability over time).
    };

    /**
     * Initializes the `RadioAvailability` as cleared (not specified / always available).
     */
    RadioAvailability(void) { Clear(); }

    /**
     * Initializes the `RadioAvailability` schedule.
     *
     * If @p aBitLength is `0`, all other parameters are ignored and the schedule is cleared (indicating always
     * available). Otherwise, @p aSlotDuration must be valid and the total schedule duration
     * (`aBitLength * SlotDurationToUsec(aSlotDuration)`) must not exceed `kMaxDuration`.
     *
     * All parameters are validated before modifying the object, so if an error is returned, the existing
     * `RadioAvailability` remains unchanged.
     *
     * Any unused trailing bits in the last byte of @p aBitmap beyond @p aBitLength are cleared to `0`.
     *
     * @param[in] aStartTime     The start time of the schedule.
     * @param[in] aSlotDuration  The duration of each slot.
     * @param[in] aBitLength     The number of slots (bits) in the schedule (`0` indicates always available).
     * @param[in] aBitmap        A pointer to the MSB-first availability bitmap.
     *
     * @retval kErrorNone         Successfully initialized the schedule.
     * @retval kErrorInvalidArgs  @p aSlotDuration is invalid or the schedule duration exceeds `kMaxDuration`.
     */
    Error Init(Radio::Time64 aStartTime, SlotDuration aSlotDuration, uint8_t aBitLength, const uint8_t *aBitmap);

    /**
     * Indicates whether a periodic availability schedule is specified (`GetBitLength() != 0`).
     *
     * When not specified (`GetBitLength() == 0`), the radio is considered always available.
     *
     * @retval TRUE   If a schedule is specified.
     * @retval FALSE  If no schedule is specified (always available).
     */
    bool IsSpecified(void) const { return mBitLength != 0; }

    /**
     * Gets the slot duration of the `RadioAvailability` schedule.
     *
     * @returns The slot duration enumerator.
     */
    SlotDuration GetSlotDuration(void) const { return static_cast<SlotDuration>(mSlotDuration); }

    /**
     * Gets the slot duration of the `RadioAvailability` schedule in microseconds.
     *
     * @returns The slot duration in microseconds.
     */
    uint32_t GetSlotDurationInUsec(void) const { return SlotDurationToUsec(GetSlotDuration()); }

    /**
     * Gets the length of the bitmap in bits (number of slots in the periodic schedule).
     *
     * @returns The bitmap length in bits (`0` if not specified).
     */
    uint8_t GetBitLength(void) const { return mBitLength; }

    /**
     * Gets the availability bitmap buffer.
     *
     * @returns A pointer to the availability bitmap byte array.
     */
    const uint8_t *GetBitmap(void) const { return mBitmap; }

    /**
     * Indicates whether the radio is available at a given time.
     *
     * @param[in] aTime  The radio time in microseconds to check.
     *
     * @retval TRUE   If the radio is available at @p aTime.
     * @retval FALSE  If the radio is not available at @p aTime.
     */
    bool IsAvailableAt(Radio::Time64 aTime) const;

    /**
     * Indicates whether the radio is continuously available throughout a given time window.
     *
     * @param[in] aWindow  The time window to check.
     *
     * @retval TRUE   If the radio is available throughout @p aWindow.
     * @retval FALSE  If the radio is unavailable during any part of @p aWindow.
     */
    bool IsAvailableIn(const TimeWindow &aWindow) const;

    /**
     * Finds the next contiguous available time window starting on or after a given time.
     *
     * If @p aTime falls within an available slot, @p aWindow starts at @p aTime and extends through the end of that
     * contiguous run of available slots. Otherwise, @p aWindow starts at the beginning of the next available slot.
     * If the radio is always available (either `!IsSpecified()` or all slots in the bitmap are available),
     * @p aWindow is marked unbounded (`aWindow.IsUnbounded()` is `true`).
     *
     * @param[in]  aTime    The radio time from which to start searching.
     * @param[out] aWindow  A reference to a `TimeWindow` to output the found available window.
     *
     * @retval kErrorNone      Successfully found an available window and populated @p aWindow.
     * @retval kErrorNotFound  No available slot exists in the schedule.
     */
    Error FindNextAvailableWindow(Radio::Time64 aTime, TimeWindow &aWindow) const;

    /**
     * Compares this `RadioAvailability` schedule with another schedule.
     *
     * If both schedules are unspecified (`!IsSpecified()`), they are considered a match and `kMatch` is returned.
     *
     * @param[in] aOther  The other `RadioAvailability` schedule to compare against.
     *
     * @returns A `CompareResult` indicating the comparison outcome.
     */
    CompareResult Compare(const RadioAvailability &aOther) const;

    /**
     * Rebases the schedule's start time and rotates its bitmap so the new start time is the closest stride boundary
     * (an exact multiple of `kStrideDuration` from the current start time) at or after @p aTime.
     *
     * Does nothing if the schedule is unspecified (`!IsSpecified()`).
     *
     * @param[in] aTime  The reference radio time in microseconds.
     */
    void RebaseStartTime(Radio::Time64 aTime);

    /**
     * Copies the `RadioAvailability` schedule into an `Info` structure.
     *
     * If `!IsSpecified()`, @p aInfo is cleared (`mNumSlots == 0`).
     *
     * @param[out] aInfo  A reference to an `Info` structure to populate.
     */
    void CopyTo(Info &aInfo) const;

private:
    static_assert(kMaxBitmapLength <= 127, "kMaxBitmapLength must fit in 7-bit mBitLength");
    static_assert((kSlotDuration625Usec <= 1) && (kSlotDuration1250Usec <= 1),
                  "SlotDuration values must fit in 1-bit mSlotDuration");

    static bool GetBit(uint8_t aBitIndex, const uint8_t (&aBitmap)[kMaxBitmapSize]);

    uint8_t  GetSlotFactor(void) const { return (mSlotDuration == kSlotDuration1250Usec) ? 2 : 1; }
    uint16_t GetTotalBaseSlots(void) const { return static_cast<uint16_t>(mBitLength) * GetSlotFactor(); }
    uint8_t  BaseSlotToBitIndex(uint32_t aBaseSlotIndex) const;
    uint8_t  DetermineBitIndex(Radio::Time64 aTime) const;
    bool     IsAvailable(uint8_t aBitIndex) const { return GetBit(aBitIndex, mBitmap); }

    uint8_t mBitLength : 7;
    uint8_t mSlotDuration : 1;
    uint8_t mBitmap[kMaxBitmapSize];
};

/**
 * Represents a Scheduled Listen Window (SLW) schedule.
 */
class ListenSchedule : public SlotGrid, public Clearable<ListenSchedule>
{
public:
    /**
     * Max minimum duration in base slots (`1..16`).
     */
    static constexpr uint8_t kMaxMinDuration = OT_THREAD_DIRECT_LISTEN_SCHEDULE_MAX_MIN_DURATION;

    /**
     * Max extended duration in base slots (`0..15`).
     */
    static constexpr uint8_t kMaxExtendedDuration = OT_THREAD_DIRECT_LISTEN_SCHEDULE_MAX_EXTENDED_DURATION;

    /**
     * Represents information for a Scheduled Listen Window (SLW).
     */
    typedef otThreadDirectListenSchedule Info;

    /**
     * Initializes the `ListenSchedule` as cleared (not specified / continuous rx-on-when-idle).
     */
    ListenSchedule(void) { Clear(); }

    /**
     * Initializes the `ListenSchedule`.
     *
     * If @p aPeriod is `0`, all other parameters are ignored and the schedule is cleared (indicating continuous
     * rx-on-when-idle mode). If an error is returned, the existing `ListenSchedule` remains unchanged.
     *
     * @param[in] aStartTime         The start (anchor) time of the schedule.
     * @param[in] aPeriod            The schedule period in units of `kSlotDuration` (`0` for rx-on-when-idle).
     * @param[in] aPhase             The phase in units of `kSlotDuration` (reduced modulo @p aPeriod).
     * @param[in] aMinDuration       The minimum listen duration in units of `kSlotDuration` (`1..kMaxMinDuration`).
     * @param[in] aExtendedDuration  The extended listen duration in units of `kSlotDuration`
     *                               (`0..kMaxExtendedDuration`).
     *
     * @retval kErrorNone         Successfully initialized the schedule.
     * @retval kErrorInvalidArgs  One or more parameters are out of valid range.
     */
    Error Init(Radio::Time64 aStartTime,
               uint16_t      aPeriod,
               uint16_t      aPhase,
               uint8_t       aMinDuration,
               uint8_t       aExtendedDuration);

    /**
     * Initializes the `ListenSchedule` from an `Info` structure.
     *
     * If `aInfo.mPeriod` is `0`, all other fields are ignored and the schedule is cleared (indicating continuous
     * rx-on-when-idle mode). If an error is returned, the existing `ListenSchedule` remains unchanged.
     *
     * @param[in] aInfo  The `Info` structure to initialize from.
     *
     * @retval kErrorNone         Successfully initialized the schedule.
     * @retval kErrorInvalidArgs  One or more fields in @p aInfo are out of valid range.
     */
    Error Init(const Info &aInfo);

    /**
     * Indicates whether a discrete listen schedule is specified (`GetPeriod() != 0`).
     *
     * When not specified (`GetPeriod() == 0`), the device is in continuous rx-on-when-idle mode.
     *
     * @retval TRUE   If a listen schedule is specified.
     * @retval FALSE  If no listen schedule is specified (continuous rx-on-when-idle).
     */
    bool IsSpecified(void) const { return mPeriod != 0; }

    /**
     * Gets the schedule period in units of `kSlotDuration`.
     *
     * @returns The period in units of `kSlotDuration` (`0` if not specified).
     */
    uint16_t GetPeriod(void) const { return mPeriod; }

    /**
     * Gets the schedule phase in units of `kSlotDuration`, specifying the offset from `GetStartTime()` to the start
     * of the active RX window.
     *
     * @returns The phase in units of `kSlotDuration`.
     */
    uint16_t GetPhase(void) const { return mPhase; }

    /**
     * Gets the minimum listen window duration in units of `kSlotDuration`.
     *
     * @returns The minimum listen window duration in units of `kSlotDuration` (`1..16`, or `0` if not specified).
     */
    uint8_t GetMinDuration(void) const { return mMinDuration; }

    /**
     * Gets the extended listen window duration in units of `kSlotDuration`.
     *
     * @returns The extended listen window duration in units of `kSlotDuration` (`0..15`, where `0` indicates
     *          unconstrained).
     */
    uint8_t GetExtendedDuration(void) const { return mExtendedDuration; }

    /**
     * Determines the listen window duration in microseconds.
     *
     * If `GetExtendedDuration()` is `0` (including when `!IsSpecified()`), the listen window duration is
     * unconstrained and `TimeWindow::kMaxDuration` is returned. Otherwise, returns the combined minimum and extended
     * duration in microseconds.
     *
     * @returns The listen window duration in microseconds (`TimeWindow::kMaxDuration` if unconstrained).
     */
    uint32_t DetermineListenDuration(void) const;

    /**
     * Finds the next Scheduled Listen Window starting on or after a given time.
     *
     * If `!IsSpecified()`, @p aWindow starts at @p aTime and is marked unbounded (`aWindow.IsUnbounded()` is `true`).
     * Otherwise, @p aWindow starts at the next listen window boundary on or after @p aTime, with duration equal to
     * `DetermineListenDuration()`.
     *
     * @param[in]  aTime    The radio time from which to start searching.
     * @param[out] aWindow  A reference to a `TimeWindow` to output the found listen window.
     */
    void FindNextListenWindow(Radio::Time64 aTime, TimeWindow &aWindow) const;

    /**
     * Rebases the schedule's start time and adjusts its phase so the new start time is the closest stride boundary
     * (an exact multiple of `kStrideDuration` from the current start time) at or after @p aTime.
     *
     * Does nothing if the schedule is unspecified (`!IsSpecified()`).
     *
     * @param[in] aTime  The reference radio time in microseconds.
     */
    void RebaseStartTime(Radio::Time64 aTime);

    /**
     * Rebases the schedule's start time and adjusts its phase to match the start time of a given `RadioAvailability`.
     *
     * Does nothing and returns `kErrorNone` if either this schedule or @p aRadioAvailability is unspecified. If the
     * start times are not slot-grid aligned (their difference is not an exact multiple of `kSlotDuration`), this
     * schedule remains unchanged and `kErrorInvalidArgs` is returned.
     *
     * @param[in] aRadioAvailability  The `RadioAvailability` whose start time to rebase to.
     *
     * @retval kErrorNone         Successfully rebased the schedule (or no-op if either is unspecified).
     * @retval kErrorInvalidArgs  The start times are not aligned to `kSlotDuration`.
     */
    Error RebaseTo(const RadioAvailability &aRadioAvailability);

    /**
     * Copies the `ListenSchedule` into an `Info` structure.
     *
     * If `!IsSpecified()`, @p aInfo is cleared (`mPeriod == 0`).
     *
     * @param[out] aInfo  A reference to an `Info` structure to populate.
     */
    void CopyTo(Info &aInfo) const;

private:
    uint16_t SlotsUntilPhase(uint16_t aSlotIndex) const;

    uint16_t mPeriod;
    uint16_t mPhase;
    uint8_t  mMinDuration;
    uint8_t  mExtendedDuration;
};

} // namespace ThreadDirect

DefineCoreType(otThreadDirectKeyId, ThreadDirect::KeyId);
DefineCoreType(otThreadDirectKey, ThreadDirect::Key);
DefineMapEnum(otRadioAvailabilitySlotDuration, ThreadDirect::RadioAvailability::SlotDuration);

} // namespace ot

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE

#endif // OT_CORE_THREAD_DIRECT_TD_TYPES_HPP_
