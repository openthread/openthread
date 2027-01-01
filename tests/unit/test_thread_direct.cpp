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
#include <openthread/thread_direct_initiator.h>
#include <openthread/thread_direct_listener.h>
#include <openthread/platform/alarm-micro.h>
#include <openthread/platform/alarm-milli.h>
#include <openthread/platform/radio.h>

#include "test_platform.h"
#include "test_util.hpp"

#include "common/bit_utils.hpp"
#include "common/code_utils.hpp"
#include "common/num_utils.hpp"
#include "instance/instance.hpp"
#include "mac/sub_mac.hpp"
#include "thread_direct/td_initiator.hpp"
#include "thread_direct/td_listener.hpp"
#include "thread_direct/td_local_radio_avail.hpp"
#include "thread_direct/td_types.hpp"

namespace ot {
namespace ThreadDirect {

#if OT_CONFIG_THREAD_DIRECT_ENABLE

static TimeWindow MakeTimeWindow(Radio::Time64 aStartTime, uint32_t aDuration)
{
    TimeWindow window;

    window.Init(aStartTime, aDuration);

    return window;
}

static bool GetMaskBit(const uint8_t *aMask, uint16_t aBitIndex)
{
    return (aMask[aBitIndex / kBitsPerByte] & (0x80 >> (aBitIndex % kBitsPerByte))) != 0;
}

static void VerifyWindowProperties(const RadioAvailability &aAvail, Radio::Time64 aQueryTime, const TimeWindow &aWindow)
{
    VerifyOrQuit(aWindow.GetStartTime() >= aQueryTime);
    VerifyOrQuit(aWindow.GetDuration() > 0);
    VerifyOrQuit(aAvail.IsAvailableIn(aWindow));
    VerifyOrQuit(aAvail.IsAvailableAt(aWindow.GetStartTime()));

    if (aWindow.GetStartTime() > aQueryTime)
    {
        VerifyOrQuit(!aAvail.IsAvailableAt(aQueryTime));
        VerifyOrQuit(!aAvail.IsAvailableAt(aWindow.GetStartTime() - 1));
    }

    if (!aWindow.IsUnbounded())
    {
        TimeWindow extendedWindow;

        VerifyOrQuit(aAvail.IsAvailableAt(aWindow.GetEndTime() - 1));
        VerifyOrQuit(!aAvail.IsAvailableAt(aWindow.GetEndTime()));

        extendedWindow.Init(aWindow.GetStartTime(), aWindow.GetDuration() + 1);
        VerifyOrQuit(!aAvail.IsAvailableIn(extendedWindow));
    }
}

void TestTimeWindow(void)
{
    TimeWindow window;

    // Default-constructed (cleared) window.
    VerifyOrQuit(window.GetStartTime() == 0);
    VerifyOrQuit(window.GetDuration() == 0);
    VerifyOrQuit(window.IsEmpty());
    VerifyOrQuit(!window.IsUnbounded());
    VerifyOrQuit(window.GetEndTime() == 0);

    // Normal initialization and end time.
    window.Init(1000, 2500);
    VerifyOrQuit(window.GetStartTime() == 1000);
    VerifyOrQuit(window.GetDuration() == 2500);
    VerifyOrQuit(!window.IsEmpty());
    VerifyOrQuit(!window.IsUnbounded());
    VerifyOrQuit(window.GetEndTime() == 3500);

    // `IsUnbounded()` boundary (`kMaxDuration - 1` vs `kMaxDuration`).
    window.Init(1000, TimeWindow::kMaxDuration - 1);
    VerifyOrQuit(window.GetStartTime() == 1000);
    VerifyOrQuit(window.GetDuration() == TimeWindow::kMaxDuration - 1);
    VerifyOrQuit(!window.IsUnbounded());
    VerifyOrQuit(window.GetEndTime() == 1000ULL + (TimeWindow::kMaxDuration - 1));

    window.Init(1000, TimeWindow::kMaxDuration);
    VerifyOrQuit(window.GetStartTime() == 1000);
    VerifyOrQuit(window.GetDuration() == TimeWindow::kMaxDuration);
    VerifyOrQuit(window.IsUnbounded());
    VerifyOrQuit(window.GetEndTime() == 1000ULL + TimeWindow::kMaxDuration);

    // `GetEndTime()` saturation at `Radio::kMaxTime64`.
    window.Init(Radio::kMaxTime64 - 10, 50);
    VerifyOrQuit(!window.IsUnbounded());
    VerifyOrQuit(window.GetEndTime() == Radio::kMaxTime64);

    window.Init(Radio::kMaxTime64, TimeWindow::kMaxDuration);
    VerifyOrQuit(window.IsUnbounded());
    VerifyOrQuit(window.GetEndTime() == Radio::kMaxTime64);

    // `Clear()` resets all fields.
    window.Clear();
    VerifyOrQuit(window.GetStartTime() == 0);
    VerifyOrQuit(window.GetDuration() == 0);
    VerifyOrQuit(window.IsEmpty());
    VerifyOrQuit(!window.IsUnbounded());
    VerifyOrQuit(window.GetEndTime() == 0);

    // `TruncateAt()` on a bounded window: after end, at end, inside, at start, and before start.
    window.Init(1000, 2500);
    window.TruncateAt(5000);
    VerifyOrQuit(window.GetStartTime() == 1000);
    VerifyOrQuit(window.GetDuration() == 2500);
    VerifyOrQuit(!window.IsEmpty());

    window.TruncateAt(3500);
    VerifyOrQuit(window.GetStartTime() == 1000);
    VerifyOrQuit(window.GetDuration() == 2500);

    window.TruncateAt(2200);
    VerifyOrQuit(window.GetStartTime() == 1000);
    VerifyOrQuit(window.GetDuration() == 1200);
    VerifyOrQuit(window.GetEndTime() == 2200);

    window.TruncateAt(1000);
    VerifyOrQuit(window.GetStartTime() == 1000);
    VerifyOrQuit(window.GetDuration() == 0);
    VerifyOrQuit(window.IsEmpty());
    VerifyOrQuit(window.GetEndTime() == 1000);

    window.Init(1000, 2500);
    window.TruncateAt(500);
    VerifyOrQuit(window.GetStartTime() == 1000);
    VerifyOrQuit(window.GetDuration() == 0);
    VerifyOrQuit(window.IsEmpty());

    // `TruncateAt()` on an unbounded window.
    window.Init(1000, TimeWindow::kMaxDuration);
    window.TruncateAt(1000ULL + TimeWindow::kMaxDuration + 500);
    VerifyOrQuit(window.IsUnbounded());

    window.TruncateAt(1000ULL + TimeWindow::kMaxDuration);
    VerifyOrQuit(window.IsUnbounded());

    window.TruncateAt(2500);
    VerifyOrQuit(!window.IsUnbounded());
    VerifyOrQuit(window.GetStartTime() == 1000);
    VerifyOrQuit(window.GetDuration() == 1500);
    VerifyOrQuit(window.GetEndTime() == 2500);

    // `TruncateAt()` near `Radio::kMaxTime64` saturation boundary.
    window.Init(Radio::kMaxTime64 - 10, 50);
    window.TruncateAt(Radio::kMaxTime64);
    VerifyOrQuit(window.GetStartTime() == Radio::kMaxTime64 - 10);
    VerifyOrQuit(window.GetDuration() == 10);
    VerifyOrQuit(window.GetEndTime() == Radio::kMaxTime64);

    // `HasStarted()`, `HasEnded()`, and `AdvanceStartTime()`.
    window.Init(1000, 2500);
    VerifyOrQuit(!window.HasStarted(999));
    VerifyOrQuit(window.HasStarted(1000));
    VerifyOrQuit(window.HasStarted(2000));
    VerifyOrQuit(!window.HasEnded(3499));
    VerifyOrQuit(window.HasEnded(3500));
    VerifyOrQuit(window.HasEnded(4000));

    window.AdvanceStartTime(500);
    VerifyOrQuit(window.GetStartTime() == 1500);
    VerifyOrQuit(window.GetDuration() == 2500);
    VerifyOrQuit(window.GetEndTime() == 4000);

    window.Init(Radio::kMaxTime64 - 100, 50);
    window.AdvanceStartTime(500);
    VerifyOrQuit(window.GetStartTime() == Radio::kMaxTime64);

    printf("TestTimeWindow() passed\n");
}

void TestRadioAvailabilityInitAndUnspecified(void)
{
    static const uint8_t kFullBitmap[RadioAvailability::kMaxBitmapSize] = {
        0xa5, 0x5a, 0xf0, 0x0f, 0xcc, 0x33, 0xaa, 0x55, 0x12, 0x34, 0x56, 0x78,
    };

    RadioAvailability avail;
    TimeWindow        window;

    VerifyOrQuit(RadioAvailability::SlotDurationToUsec(RadioAvailability::kSlotDuration625Usec) == 625);
    VerifyOrQuit(RadioAvailability::SlotDurationToUsec(RadioAvailability::kSlotDuration1250Usec) == 1250);
    VerifyOrQuit(RadioAvailability::IsSlotDurationValid(RadioAvailability::kSlotDuration625Usec));
    VerifyOrQuit(RadioAvailability::IsSlotDurationValid(RadioAvailability::kSlotDuration1250Usec));
    VerifyOrQuit(!RadioAvailability::IsSlotDurationValid(2));

    // Default-constructed (unspecified) availability.
    VerifyOrQuit(!avail.IsSpecified());
    VerifyOrQuit(avail.GetBitLength() == 0);
    VerifyOrQuit(avail.GetStartTime() == 0);

    VerifyOrQuit(avail.IsAvailableAt(0));
    VerifyOrQuit(avail.IsAvailableAt(1));
    VerifyOrQuit(avail.IsAvailableAt(123456789ULL));
    VerifyOrQuit(avail.IsAvailableAt(Radio::kMaxTime64));

    VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(0, 0)));
    VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(0, 100000)));
    VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(500000, TimeWindow::kMaxDuration)));
    VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(Radio::kMaxTime64 - 10, 100)));

    SuccessOrQuit(avail.FindNextAvailableWindow(0, window));
    VerifyOrQuit(window.GetStartTime() == 0);
    VerifyOrQuit(window.IsUnbounded());

    SuccessOrQuit(avail.FindNextAvailableWindow(987654321ULL, window));
    VerifyOrQuit(window.GetStartTime() == 987654321ULL);
    VerifyOrQuit(window.IsUnbounded());

    SuccessOrQuit(avail.FindNextAvailableWindow(Radio::kMaxTime64, window));
    VerifyOrQuit(window.GetStartTime() == Radio::kMaxTime64);
    VerifyOrQuit(window.IsUnbounded());

    // Invalid bit lengths (> kMaxDuration / slotDur) and invalid slot durations.
    VerifyOrQuit(avail.Init(1000, RadioAvailability::kSlotDuration625Usec, RadioAvailability::kMaxBitmapLength + 1,
                            kFullBitmap) == kErrorInvalidArgs);
    VerifyOrQuit(!avail.IsSpecified());

    VerifyOrQuit(avail.Init(1000, RadioAvailability::kSlotDuration1250Usec, 49, kFullBitmap) == kErrorInvalidArgs);
    VerifyOrQuit(!avail.IsSpecified());

    VerifyOrQuit(avail.Init(1000, RadioAvailability::kSlotDuration1250Usec, NumericLimits<uint8_t>::kMax,
                            kFullBitmap) == kErrorInvalidArgs);
    VerifyOrQuit(!avail.IsSpecified());

    VerifyOrQuit(avail.Init(1000, static_cast<RadioAvailability::SlotDuration>(2), 8, kFullBitmap) ==
                 kErrorInvalidArgs);
    VerifyOrQuit(!avail.IsSpecified());

    // Valid initialization at maximum bit length for 625 us (96 bits = 12 bytes) and 1250 us (48 bits = 6 bytes).
    SuccessOrQuit(
        avail.Init(42000, RadioAvailability::kSlotDuration625Usec, RadioAvailability::kMaxBitmapLength, kFullBitmap));
    VerifyOrQuit(avail.IsSpecified());
    VerifyOrQuit(avail.GetStartTime() == 42000);
    VerifyOrQuit(avail.GetSlotDuration() == RadioAvailability::kSlotDuration625Usec);
    VerifyOrQuit(avail.GetSlotDurationInUsec() == 625);
    VerifyOrQuit(avail.GetBitLength() == RadioAvailability::kMaxBitmapLength);
    VerifyOrQuit(memcmp(avail.GetBitmap(), kFullBitmap, sizeof(kFullBitmap)) == 0);

    SuccessOrQuit(avail.Init(42000, RadioAvailability::kSlotDuration1250Usec, 48, kFullBitmap));
    VerifyOrQuit(avail.IsSpecified());
    VerifyOrQuit(avail.GetStartTime() == 42000);
    VerifyOrQuit(avail.GetSlotDuration() == RadioAvailability::kSlotDuration1250Usec);
    VerifyOrQuit(avail.GetSlotDurationInUsec() == 1250);
    VerifyOrQuit(avail.GetBitLength() == 48);
    VerifyOrQuit(memcmp(avail.GetBitmap(), kFullBitmap, 6) == 0);

    // Invalid `Init()` calls must leave the existing `RadioAvailability` unchanged.
    VerifyOrQuit(avail.Init(99999, static_cast<RadioAvailability::SlotDuration>(2), 8, kFullBitmap) ==
                 kErrorInvalidArgs);
    VerifyOrQuit(avail.Init(99999, RadioAvailability::kSlotDuration1250Usec, 49, kFullBitmap) == kErrorInvalidArgs);
    VerifyOrQuit(avail.Init(99999, RadioAvailability::kSlotDuration625Usec, RadioAvailability::kMaxBitmapLength + 1,
                            kFullBitmap) == kErrorInvalidArgs);
    VerifyOrQuit(avail.IsSpecified());
    VerifyOrQuit(avail.GetStartTime() == 42000);
    VerifyOrQuit(avail.GetSlotDuration() == RadioAvailability::kSlotDuration1250Usec);
    VerifyOrQuit(avail.GetBitLength() == 48);
    VerifyOrQuit(memcmp(avail.GetBitmap(), kFullBitmap, 6) == 0);

    // Re-initializing with bit length 0 (including with `nullptr` bitmap) marks it unspecified.
    SuccessOrQuit(avail.Init(1000, RadioAvailability::kSlotDuration625Usec, 0, nullptr));
    VerifyOrQuit(!avail.IsSpecified());
    VerifyOrQuit(avail.GetBitLength() == 0);
    VerifyOrQuit(avail.GetStartTime() == 0);
    VerifyOrQuit(avail.IsAvailableAt(500));

    // Verify `CopyTo()` for 625 us, 1250 us, and unspecified schedules.
    {
        static const uint8_t kZeroBytes[OT_RADIO_AVAILABILITY_MAX_BITMAP_SIZE] = {0};

        RadioAvailability::Info info;

        SuccessOrQuit(avail.Init(42000, RadioAvailability::kSlotDuration625Usec, RadioAvailability::kMaxBitmapLength,
                                 kFullBitmap));
        avail.CopyTo(info);
        VerifyOrQuit(info.mStartTime == 42000);
        VerifyOrQuit(info.mSlotDuration == OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US);
        VerifyOrQuit(info.mNumSlots == RadioAvailability::kMaxBitmapLength);
        VerifyOrQuit(memcmp(info.mBitmap, kFullBitmap, sizeof(kFullBitmap)) == 0);

        SuccessOrQuit(avail.Init(42000, RadioAvailability::kSlotDuration1250Usec, 48, kFullBitmap));
        avail.CopyTo(info);
        VerifyOrQuit(info.mStartTime == 42000);
        VerifyOrQuit(info.mSlotDuration == OT_RADIO_AVAILABILITY_SLOT_DURATION_1250_US);
        VerifyOrQuit(info.mNumSlots == 48);
        VerifyOrQuit(memcmp(info.mBitmap, kFullBitmap, 6) == 0);
        VerifyOrQuit(memcmp(info.mBitmap + 6, kZeroBytes, sizeof(info.mBitmap) - 6) == 0);

        avail.Clear();
        avail.CopyTo(info);
        VerifyOrQuit(info.mStartTime == 0);
        VerifyOrQuit(info.mSlotDuration == OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US);
        VerifyOrQuit(info.mNumSlots == 0);
        VerifyOrQuit(memcmp(info.mBitmap, kZeroBytes, sizeof(info.mBitmap)) == 0);
    }

    // Re-initialize and then `Clear()`.
    SuccessOrQuit(avail.Init(1000, RadioAvailability::kSlotDuration625Usec, 8, kFullBitmap));
    VerifyOrQuit(avail.IsSpecified());
    VerifyOrQuit(avail.GetSlotDuration() == RadioAvailability::kSlotDuration625Usec);
    VerifyOrQuit(avail.GetSlotDurationInUsec() == 625);
    avail.Clear();
    VerifyOrQuit(!avail.IsSpecified());
    VerifyOrQuit(avail.GetBitLength() == 0);
    VerifyOrQuit(avail.GetStartTime() == 0);

    // Verify unused trailing bits in the last byte and remaining bytes are cleared to 0.
    for (uint8_t bitLen = RadioAvailability::kMaxBitmapLength; bitLen >= 1; bitLen--)
    {
        uint8_t allOnes[RadioAvailability::kMaxBitmapSize];
        uint8_t expected[RadioAvailability::kMaxBitmapSize];
        uint8_t numBytes     = BytesForBitSize(bitLen);
        uint8_t numExtraBits = bitLen % kBitsPerByte;

        memset(allOnes, 0xff, sizeof(allOnes));
        ClearAllBytes(expected);
        memset(expected, 0xff, numBytes);

        if (numExtraBits != 0)
        {
            expected[numBytes - 1] = static_cast<uint8_t>(0xff << (kBitsPerByte - numExtraBits));
        }

        SuccessOrQuit(avail.Init(1000, RadioAvailability::kSlotDuration625Usec, bitLen, allOnes));
        VerifyOrQuit(avail.GetBitLength() == bitLen);
        VerifyOrQuit(memcmp(avail.GetBitmap(), expected, sizeof(expected)) == 0);
    }

    printf("TestRadioAvailabilityInitAndUnspecified() passed\n");
}

void TestRadioAvailabilityIsAvailableAt(void)
{
    static const RadioAvailability::SlotDuration kSlotDurations[] = {
        RadioAvailability::kSlotDuration625Usec,
        RadioAvailability::kSlotDuration1250Usec,
    };

    // 8-bit pattern 0xb2 = 0b10110010:
    // Slot 0: 1, Slot 1: 0, Slot 2: 1, Slot 3: 1, Slot 4: 0, Slot 5: 0, Slot 6: 1, Slot 7: 0
    static const uint8_t kBitmap8[]      = {0xb2};
    static const bool    kExpected8[8]   = {true, false, true, true, false, false, true, false};
    static const int32_t kCyclesToTest[] = {-10, -3, -2, -1, 0, 1, 2, 3, 10};

    // 16-bit pattern for testing non-byte-aligned bit lengths (1..13).
    static const uint8_t kPattern16[] = {0b10110100, 0b11010010};

    for (RadioAvailability::SlotDuration slotDuration : kSlotDurations)
    {
        uint32_t          slotDur   = RadioAvailability::SlotDurationToUsec(slotDuration);
        Radio::Time64     startTime = 1000000ULL;
        RadioAvailability avail;

        SuccessOrQuit(avail.Init(startTime, slotDuration, 8, kBitmap8));

        for (int32_t cycle : kCyclesToTest)
        {
            for (uint8_t slot = 0; slot < 8; slot++)
            {
                int64_t       slotOffset   = static_cast<int64_t>(cycle) * 8 + slot;
                Radio::Time64 slotStart    = static_cast<Radio::Time64>(static_cast<int64_t>(startTime) +
                                                                        slotOffset * static_cast<int64_t>(slotDur));
                bool          expected     = kExpected8[slot];
                bool          prevExpected = kExpected8[(slot + 7) % 8];
                bool          nextExpected = kExpected8[(slot + 1) % 8];

                VerifyOrQuit(avail.IsAvailableAt(slotStart - 1) == prevExpected);
                VerifyOrQuit(avail.IsAvailableAt(slotStart) == expected);
                VerifyOrQuit(avail.IsAvailableAt(slotStart + 1) == expected);
                VerifyOrQuit(avail.IsAvailableAt(slotStart + slotDur / 2) == expected);
                VerifyOrQuit(avail.IsAvailableAt(slotStart + slotDur - 1) == expected);
                VerifyOrQuit(avail.IsAvailableAt(slotStart + slotDur) == nextExpected);
            }
        }

        // Also test with `startTime == 0`.
        SuccessOrQuit(avail.Init(0, slotDuration, 8, kBitmap8));
        for (uint8_t cycle = 0; cycle < 4; cycle++)
        {
            for (uint8_t slot = 0; slot < 8; slot++)
            {
                Radio::Time64 slotStart = static_cast<Radio::Time64>(cycle * 8 + slot) * slotDur;

                VerifyOrQuit(avail.IsAvailableAt(slotStart) == kExpected8[slot]);
                VerifyOrQuit(avail.IsAvailableAt(slotStart + slotDur - 1) == kExpected8[slot]);
            }
        }

        // Test non-byte-aligned bit lengths (1 through 13).
        for (uint8_t bitLen = 1; bitLen <= 13; bitLen++)
        {
            SuccessOrQuit(avail.Init(startTime, slotDuration, bitLen, kPattern16));

            for (int32_t slotOffset = -3 * bitLen; slotOffset <= 3 * bitLen; slotOffset++)
            {
                int32_t       modIndex  = ((slotOffset % bitLen) + bitLen) % bitLen;
                bool          expected  = GetMaskBit(kPattern16, static_cast<uint8_t>(modIndex));
                Radio::Time64 slotStart = static_cast<Radio::Time64>(static_cast<int64_t>(startTime) +
                                                                     slotOffset * static_cast<int64_t>(slotDur));

                VerifyOrQuit(avail.IsAvailableAt(slotStart) == expected);
                VerifyOrQuit(avail.IsAvailableAt(slotStart + slotDur / 2) == expected);
                VerifyOrQuit(avail.IsAvailableAt(slotStart + slotDur - 1) == expected);
            }
        }
    }

    printf("TestRadioAvailabilityIsAvailableAt() passed\n");
}

void TestRadioAvailabilityIsAvailableIn(void)
{
    static const RadioAvailability::SlotDuration kSlotDurations[] = {
        RadioAvailability::kSlotDuration625Usec,
        RadioAvailability::kSlotDuration1250Usec,
    };

    // 6-bit pattern: 0b110101 (with trailing bits set to 1 in `0xd7` to ensure trailing bits are ignored).
    // Slot 0: 1, Slot 1: 1, Slot 2: 0, Slot 3: 1, Slot 4: 0, Slot 5: 1.
    // Note that Slot 5 (1) wraps around into Slot 0 (1) and Slot 1 (1), creating a 3-slot available run!
    static const uint8_t kBitmap6[] = {0b11010111};
    static const uint8_t kAllOnes[] = {0xff, 0xff};

    for (RadioAvailability::SlotDuration slotDuration : kSlotDurations)
    {
        uint32_t          slotDur   = RadioAvailability::SlotDurationToUsec(slotDuration);
        Radio::Time64     startTime = 500000ULL;
        RadioAvailability avail;

        SuccessOrQuit(avail.Init(startTime, slotDuration, 6, kBitmap6));

        // 1. Zero-duration windows (`GetDuration() == 0`).
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime, 0)));
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime + 2 * slotDur - 1, 0)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime + 2 * slotDur, 0)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime + 2 * slotDur + 100, 0)));
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime - 1, 0)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime - slotDur - 1, 0)));

        // 2. 1-microsecond windows at exact slot boundaries.
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime, 1)));
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime + 2 * slotDur - 1, 1)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime + 2 * slotDur - 1, 2)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime + 2 * slotDur, 1)));

        // 3. Single-slot window aligned with isolated available Slot 3 `[startTime + 3 * slotDur, startTime + 4 *
        // slotDur)`.
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime + 3 * slotDur, slotDur)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime + 3 * slotDur, slotDur + 1)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime + 3 * slotDur - 1, slotDur)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime + 3 * slotDur - 1, 2)));

        // 4. Short windows (< slotDur) straddling a boundary between two slots.
        // Between Slot 0 (1) and Slot 1 (1): available.
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime + slotDur - 10, 20)));
        // Between Slot 1 (1) and Slot 2 (0): unavailable.
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime + 2 * slotDur - 10, 20)));
        // Between Slot 2 (0) and Slot 3 (1): unavailable.
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime + 3 * slotDur - 10, 20)));
        // Between Slot 5 (1) and Slot 0 (1) across `startTime`: available.
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime - 10, 20)));
        // Between Slot 4 (0) and Slot 5 (1) before `startTime`: unavailable.
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime - slotDur - 10, 20)));

        // 5. Multi-slot window spanning the 3-slot contiguous run `[Slot 5, Slot 0, Slot 1]` across `startTime`.
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime - slotDur, 3 * slotDur)));
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime - slotDur + 50, 3 * slotDur - 100)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime - slotDur - 1, 3 * slotDur + 1)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime - slotDur, 3 * slotDur + 1)));

        // 6. Same 3-slot wrap-around run in a later cycle `[startTime + 5 * slotDur, startTime + 8 * slotDur)`.
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime + 5 * slotDur, 3 * slotDur)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime + 5 * slotDur - 1, 3 * slotDur + 1)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime + 5 * slotDur, 3 * slotDur + 1)));
        VerifyOrQuit(!avail.IsAvailableIn(MakeTimeWindow(startTime, TimeWindow::kMaxDuration)));

        // 7. All-ones bitmap with `TimeWindow::kMaxDuration`.
        SuccessOrQuit(avail.Init(startTime, slotDuration, 11, kAllOnes));
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime, TimeWindow::kMaxDuration)));
        VerifyOrQuit(avail.IsAvailableIn(MakeTimeWindow(startTime - 12345, TimeWindow::kMaxDuration)));
    }

    printf("TestRadioAvailabilityIsAvailableIn() passed\n");
}

void TestRadioAvailabilityFindNextAvailableWindow(void)
{
    static const RadioAvailability::SlotDuration kSlotDurations[] = {
        RadioAvailability::kSlotDuration625Usec,
        RadioAvailability::kSlotDuration1250Usec,
    };

    for (RadioAvailability::SlotDuration slotDuration : kSlotDurations)
    {
        uint32_t          slotDur   = RadioAvailability::SlotDurationToUsec(slotDuration);
        uint8_t           maxBitLen = static_cast<uint8_t>(RadioAvailability::kMaxDuration / slotDur);
        Radio::Time64     startTime = 2000000ULL;
        RadioAvailability avail;
        TimeWindow        window;

        // 1. All-zeros schedules (including non-byte-aligned with trailing 1s in unused bits) -> `kErrorNotFound`.
        {
            static const uint8_t kZeroBytes[RadioAvailability::kMaxBitmapSize] = {0};
            static const uint8_t kOneBitZeroWithTrailingOnes[]                 = {0x7f};
            static const uint8_t kFiveBitsZeroWithTrailingOnes[]               = {0x07};
            static const uint8_t kThirteenBitsZeroWithTrailingOnes[]           = {0x00, 0x07};

            SuccessOrQuit(avail.Init(startTime, slotDuration, 8, kZeroBytes));
            VerifyOrQuit(avail.FindNextAvailableWindow(startTime, window) == kErrorNotFound);
            VerifyOrQuit(avail.FindNextAvailableWindow(startTime - 5000, window) == kErrorNotFound);

            SuccessOrQuit(avail.Init(startTime, slotDuration, maxBitLen, kZeroBytes));
            VerifyOrQuit(avail.FindNextAvailableWindow(startTime, window) == kErrorNotFound);

            SuccessOrQuit(avail.Init(startTime, slotDuration, 1, kOneBitZeroWithTrailingOnes));
            VerifyOrQuit(avail.FindNextAvailableWindow(startTime, window) == kErrorNotFound);
            VerifyOrQuit(avail.FindNextAvailableWindow(startTime - 1, window) == kErrorNotFound);

            SuccessOrQuit(avail.Init(startTime, slotDuration, 5, kFiveBitsZeroWithTrailingOnes));
            VerifyOrQuit(avail.FindNextAvailableWindow(startTime, window) == kErrorNotFound);

            SuccessOrQuit(avail.Init(startTime, slotDuration, 13, kThirteenBitsZeroWithTrailingOnes));
            VerifyOrQuit(avail.FindNextAvailableWindow(startTime, window) == kErrorNotFound);
        }

        // 2. All-ones schedules (1 bit, 5 bits with trailing 0s, and max bits) -> `TimeWindow::kMaxDuration`.
        {
            static const uint8_t kOneBitOne[]                                = {0x80};
            static const uint8_t kFiveBitsOneWithTrailingZeros[]             = {0xf8};
            static const uint8_t kAllOnes[RadioAvailability::kMaxBitmapSize] = {
                0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
            };

            SuccessOrQuit(avail.Init(startTime, slotDuration, 1, kOneBitOne));
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime - 1234, window));
            VerifyOrQuit(window.GetStartTime() == startTime - 1234);
            VerifyOrQuit(window.IsUnbounded());
            VerifyWindowProperties(avail, startTime - 1234, window);

            SuccessOrQuit(avail.Init(startTime, slotDuration, 5, kFiveBitsOneWithTrailingZeros));
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime + 333, window));
            VerifyOrQuit(window.GetStartTime() == startTime + 333);
            VerifyOrQuit(window.IsUnbounded());
            VerifyWindowProperties(avail, startTime + 333, window);

            SuccessOrQuit(avail.Init(startTime, slotDuration, maxBitLen, kAllOnes));
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime, window));
            VerifyOrQuit(window.GetStartTime() == startTime);
            VerifyOrQuit(window.IsUnbounded());
        }

        // 3. 1-Available / 1-Unavailable alternating (`mBitLength = 2`, `0b10` = `0x80`).
        {
            static const uint8_t kAlternating[] = {0x80};

            SuccessOrQuit(avail.Init(startTime, slotDuration, 2, kAlternating));

            // At start of available Slot 0.
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime, window));
            VerifyOrQuit(window.GetStartTime() == startTime);
            VerifyOrQuit(window.GetDuration() == slotDur);
            VerifyWindowProperties(avail, startTime, window);

            // Partway through Slot 0.
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime + 100, window));
            VerifyOrQuit(window.GetStartTime() == startTime + 100);
            VerifyOrQuit(window.GetDuration() == slotDur - 100);
            VerifyWindowProperties(avail, startTime + 100, window);

            // At start of unavailable Slot 1 -> jumps to next Slot 0 (`startTime + 2 * slotDur`).
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime + slotDur, window));
            VerifyOrQuit(window.GetStartTime() == startTime + 2 * slotDur);
            VerifyOrQuit(window.GetDuration() == slotDur);
            VerifyWindowProperties(avail, startTime + slotDur, window);

            // 1 us before `startTime` (which is the end of unavailable Slot 1 in previous cycle).
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime - 1, window));
            VerifyOrQuit(window.GetStartTime() == startTime);
            VerifyOrQuit(window.GetDuration() == slotDur);
            VerifyWindowProperties(avail, startTime - 1, window);
        }

        // 4. 6-bit pattern `0b110101` (`0xd4`):
        // Slots: 0:1, 1:1, 2:0, 3:1, 4:0, 5:1 (Slots 5, 0, 1 form a 3-slot wrap-around available window).
        {
            static const uint8_t kBitmap6[] = {0xd4};

            SuccessOrQuit(avail.Init(startTime, slotDuration, 6, kBitmap6));

            // At `startTime` (Slot 0): covers Slots 0 and 1 (`2 * slotDur`).
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime, window));
            VerifyOrQuit(window.GetStartTime() == startTime);
            VerifyOrQuit(window.GetDuration() == 2 * slotDur);
            VerifyWindowProperties(avail, startTime, window);

            // Mid-Slot 0 (`startTime + 50`): covers remainder of Slot 0 + Slot 1.
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime + 50, window));
            VerifyOrQuit(window.GetStartTime() == startTime + 50);
            VerifyOrQuit(window.GetDuration() == 2 * slotDur - 50);
            VerifyWindowProperties(avail, startTime + 50, window);

            // Last microsecond of Slot 1 (`startTime + 2 * slotDur - 1`): duration is 1 us.
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime + 2 * slotDur - 1, window));
            VerifyOrQuit(window.GetStartTime() == startTime + 2 * slotDur - 1);
            VerifyOrQuit(window.GetDuration() == 1);
            VerifyWindowProperties(avail, startTime + 2 * slotDur - 1, window);

            // Start of unavailable Slot 2 (`startTime + 2 * slotDur`): next available is Slot 3 (`1 * slotDur`).
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime + 2 * slotDur, window));
            VerifyOrQuit(window.GetStartTime() == startTime + 3 * slotDur);
            VerifyOrQuit(window.GetDuration() == slotDur);
            VerifyWindowProperties(avail, startTime + 2 * slotDur, window);

            // Start of Slot 5 (`startTime + 5 * slotDur`): wraps around through Slots 5, 0, 1 (`3 * slotDur`).
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime + 5 * slotDur, window));
            VerifyOrQuit(window.GetStartTime() == startTime + 5 * slotDur);
            VerifyOrQuit(window.GetDuration() == 3 * slotDur);
            VerifyWindowProperties(avail, startTime + 5 * slotDur, window);

            // Before `startTime` at start of Slot 5 (`startTime - slotDur`): crosses `startTime` (`3 * slotDur`).
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime - slotDur, window));
            VerifyOrQuit(window.GetStartTime() == startTime - slotDur);
            VerifyOrQuit(window.GetDuration() == 3 * slotDur);
            VerifyWindowProperties(avail, startTime - slotDur, window);

            // Before `startTime` at `startTime - 1` (last us of Slot 5): `1 + 2 * slotDur`.
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime - 1, window));
            VerifyOrQuit(window.GetStartTime() == startTime - 1);
            VerifyOrQuit(window.GetDuration() == 2 * slotDur + 1);
            VerifyWindowProperties(avail, startTime - 1, window);

            // Before `startTime` in unavailable Slot 4 (`startTime - 2 * slotDur + 10`):
            // next window starts at `startTime - slotDur` with duration `3 * slotDur`.
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime - 2 * slotDur + 10, window));
            VerifyOrQuit(window.GetStartTime() == startTime - slotDur);
            VerifyOrQuit(window.GetDuration() == 3 * slotDur);
            VerifyWindowProperties(avail, startTime - 2 * slotDur + 10, window);
        }

        // 5. 7-bit pattern `0b0011000` (`0x30` with trailing 1s `0x31`):
        // Slots: 0:0, 1:0, 2:1, 3:1, 4:0, 5:0, 6:0.
        // Unavailable run wraps around from Slot 4, 5, 6 into Slot 0, 1 (5 consecutive unavailable slots).
        {
            static const uint8_t kBitmap7[] = {0b00110001};

            SuccessOrQuit(avail.Init(startTime, slotDuration, 7, kBitmap7));

            // Query in Slot 4 (`startTime + 4 * slotDur + 123`):
            // Must skip Slots 4, 5, 6, 0, 1 and land at Slot 2 of the next cycle (`startTime + 9 * slotDur`).
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime + 4 * slotDur + 123, window));
            VerifyOrQuit(window.GetStartTime() == startTime + 9 * slotDur);
            VerifyOrQuit(window.GetDuration() == 2 * slotDur);
            VerifyWindowProperties(avail, startTime + 4 * slotDur + 123, window);

            // Query before `startTime` in Slot 4 of previous cycle (`startTime - 3 * slotDur + 50`):
            // Must skip Slots 4, 5, 6 (before `startTime`) and Slots 0, 1 (after `startTime`),
            // landing at `startTime + 2 * slotDur` with duration `2 * slotDur`.
            SuccessOrQuit(avail.FindNextAvailableWindow(startTime - 3 * slotDur + 50, window));
            VerifyOrQuit(window.GetStartTime() == startTime + 2 * slotDur);
            VerifyOrQuit(window.GetDuration() == 2 * slotDur);
            VerifyWindowProperties(avail, startTime - 3 * slotDur + 50, window);

            // Step through 10 consecutive windows starting from `startTime - 10 * slotDur` by advancing
            // `queryTime = window.GetEndTime()`.
            {
                Radio::Time64 queryTime = startTime - 10 * slotDur;

                for (uint8_t iter = 0; iter < 10; iter++)
                {
                    SuccessOrQuit(avail.FindNextAvailableWindow(queryTime, window));
                    VerifyWindowProperties(avail, queryTime, window);
                    VerifyOrQuit(window.GetDuration() == 2 * slotDur);
                    queryTime = window.GetEndTime();
                }
            }
        }
    }

    printf("TestRadioAvailabilityFindNextAvailableWindow() passed\n");
}

void TestRadioAvailabilityCompare(void)
{
    static const uint8_t  kBitmapA[]       = {0xa6}; // 1010_0110
    static const uint8_t  kBitmapAShift3[] = {0x35}; // 0011_0101 (kBitmapA rotated left by 3)
    static const uint8_t  kBitmapB[]       = {0xa7}; // 1010_0111
    static const uint8_t  kBitmap16[]      = {0xa6, 0xa6};
    static const uint64_t kBaseStartTime   = 100000;

    RadioAvailability availA;
    RadioAvailability availB;

    // Both unspecified.
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMatch);

    // One unspecified, one specified.
    SuccessOrQuit(availA.Init(kBaseStartTime, RadioAvailability::kSlotDuration625Usec, 8, kBitmapA));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMismatchUnspecified);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMismatchUnspecified);

    // Different slot durations.
    SuccessOrQuit(availB.Init(kBaseStartTime, RadioAvailability::kSlotDuration1250Usec, 8, kBitmapA));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMismatchSlotDuration);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMismatchSlotDuration);

    // Different bit lengths (period), checked before alignment.
    SuccessOrQuit(availB.Init(kBaseStartTime + 1, RadioAvailability::kSlotDuration625Usec, 16, kBitmap16));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMismatchPeriod);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMismatchPeriod);

    // Unaligned start times.
    SuccessOrQuit(availB.Init(kBaseStartTime + 1, RadioAvailability::kSlotDuration625Usec, 8, kBitmapA));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMismatchAlignment);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMismatchAlignment);

    SuccessOrQuit(availB.Init(kBaseStartTime - 624, RadioAvailability::kSlotDuration625Usec, 8, kBitmapA));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMismatchAlignment);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMismatchAlignment);

    // Exact match.
    SuccessOrQuit(availB.Init(kBaseStartTime, RadioAvailability::kSlotDuration625Usec, 8, kBitmapA));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMatch);

    // Aligned start times, shifted by 3 slots (and 3 + 8 = 11 slots) forward and backward.
    SuccessOrQuit(availB.Init(kBaseStartTime + 3 * 625, RadioAvailability::kSlotDuration625Usec, 8, kBitmapAShift3));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMatch);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMatch);

    SuccessOrQuit(availB.Init(kBaseStartTime + 11 * 625, RadioAvailability::kSlotDuration625Usec, 8, kBitmapAShift3));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMatch);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMatch);

    SuccessOrQuit(availB.Init(kBaseStartTime - 5 * 625, RadioAvailability::kSlotDuration625Usec, 8, kBitmapAShift3));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMatch);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMatch);

    // Aligned by full period (8 slots) backward.
    SuccessOrQuit(availB.Init(kBaseStartTime - 8 * 625, RadioAvailability::kSlotDuration625Usec, 8, kBitmapA));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMatch);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMatch);

    // Aligned start times, non-matching pattern.
    SuccessOrQuit(availB.Init(kBaseStartTime + 3 * 625, RadioAvailability::kSlotDuration625Usec, 8, kBitmapB));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMismatchPattern);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMismatchPattern);

    // 1250 us slot duration: 625 us shift is misaligned for 1250 us RAM, while 3 * 1250 us matches shifted pattern.
    SuccessOrQuit(availA.Init(kBaseStartTime, RadioAvailability::kSlotDuration1250Usec, 8, kBitmapA));
    SuccessOrQuit(availB.Init(kBaseStartTime + 625, RadioAvailability::kSlotDuration1250Usec, 8, kBitmapA));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMismatchAlignment);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMismatchAlignment);

    SuccessOrQuit(availB.Init(kBaseStartTime + 3 * 1250, RadioAvailability::kSlotDuration1250Usec, 8, kBitmapAShift3));
    VerifyOrQuit(availA.Compare(availB) == RadioAvailability::kMatch);
    VerifyOrQuit(availB.Compare(availA) == RadioAvailability::kMatch);

    printf("TestRadioAvailabilityCompare() passed\n");
}

void TestRadioAvailabilityRebaseStartTime(void)
{
    static const RadioAvailability::SlotDuration kSlotDurs[] = {
        RadioAvailability::kSlotDuration625Usec,
        RadioAvailability::kSlotDuration1250Usec,
    };
    static const uint64_t kStrideDur     = SlotGrid::kStrideDuration;
    static const uint64_t kBaseStartTime = 500123;

    uint8_t bitmap[RadioAvailability::kMaxBitmapSize];

    VerifyOrQuit(SlotGrid::kStrideSlots == 16);
    VerifyOrQuit(SlotGrid::kStrideDuration == 10000);

    for (uint8_t i = 0; i < sizeof(bitmap); i++)
    {
        bitmap[i] = static_cast<uint8_t>(0xa5 + i * 17);
    }

    // Rebase on unspecified schedule is a no-op.
    {
        RadioAvailability avail;

        avail.RebaseStartTime(kBaseStartTime);
        VerifyOrQuit(!avail.IsSpecified());
        avail.RebaseStartTime(0);
        VerifyOrQuit(!avail.IsSpecified());
    }

    for (RadioAvailability::SlotDuration slotDuration : kSlotDurs)
    {
        uint64_t      slotDur      = RadioAvailability::SlotDurationToUsec(slotDuration);
        uint8_t       maxBitLen    = static_cast<uint8_t>(RadioAvailability::kMaxDuration / slotDur);
        const uint8_t bitLengths[] = {1, 5, 8, 12, 13, 16, maxBitLen};

        for (uint8_t bitLength : bitLengths)
        {
            const uint64_t queryTimes[] = {
                0,
                kBaseStartTime,
                kBaseStartTime + 1,
                kBaseStartTime + slotDur - 1,
                kBaseStartTime + slotDur,
                kBaseStartTime + kStrideDur - 1,
                kBaseStartTime + kStrideDur,
                kBaseStartTime + 3 * kStrideDur + 200,
                kBaseStartTime + (bitLength + 5) * slotDur,
                kBaseStartTime + (2 * bitLength + 7) * slotDur + slotDur / 2,
                kBaseStartTime - 1,
                kBaseStartTime - slotDur,
                kBaseStartTime - kStrideDur + 1,
                kBaseStartTime - kStrideDur,
                kBaseStartTime - 3 * kStrideDur - 100,
                kBaseStartTime - (bitLength + 3) * slotDur + 100,
            };

            RadioAvailability orig;

            SuccessOrQuit(orig.Init(kBaseStartTime, slotDuration, bitLength, bitmap));

            for (Radio::Time64 queryTime : queryTimes)
            {
                RadioAvailability rebased = orig;

                rebased.RebaseStartTime(queryTime);

                VerifyOrQuit(rebased.GetStartTime() >= queryTime);
                VerifyOrQuit((rebased.GetStartTime() - queryTime) < kStrideDur);
                VerifyOrQuit(rebased.IsStrideAlignedWith(orig));
                VerifyOrQuit(rebased.Compare(orig) == RadioAvailability::kMatch);
                VerifyOrQuit(orig.Compare(rebased) == RadioAvailability::kMatch);
            }
        }
    }

    printf("TestRadioAvailabilityRebaseStartTime() passed\n");
}

void TestSlotGridSyncToStrideBoundary(void)
{
    static const uint8_t  kBitmap[]       = {0xa5};
    static const uint64_t kStrideDur      = SlotGrid::kStrideDuration;
    static const uint64_t kBaseStartTime  = 500000;
    static const uint32_t kMaxDrift       = 4000;
    static const int64_t  kStrideShifts[] = {-20, -1, 0, 1, 20, 1000};
    static const uint32_t kDrifts[]       = {0, 1, 50, 625, 2500, kMaxDrift};

    // Exact boundaries, positive drift, and negative drift across `RadioAvailability` (625 and 1250 us) and
    // `ListenSchedule`.
    for (int64_t strideShift : kStrideShifts)
    {
        Radio::Time64 targetBoundary = static_cast<Radio::Time64>(static_cast<int64_t>(kBaseStartTime) +
                                                                  strideShift * static_cast<int64_t>(kStrideDur));

        for (uint32_t drift : kDrifts)
        {
            RadioAvailability ram625;
            RadioAvailability ram1250;
            ListenSchedule    slw;

            // Positive drift (`targetBoundary + drift`).
            SuccessOrQuit(ram625.Init(kBaseStartTime, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
            SuccessOrQuit(ram1250.Init(kBaseStartTime, RadioAvailability::kSlotDuration1250Usec, 8, kBitmap));
            SuccessOrQuit(slw.Init(kBaseStartTime, 16, 3, 2, 1));

            SuccessOrQuit(ram625.SyncToStrideBoundary(targetBoundary + drift, (drift == 0) ? 0 : kMaxDrift));
            VerifyOrQuit(ram625.GetStartTime() == kBaseStartTime + drift);
            VerifyOrQuit(ram625.GetSlotDuration() == RadioAvailability::kSlotDuration625Usec);
            VerifyOrQuit(ram625.GetBitLength() == 8);
            VerifyOrQuit(ram625.GetBitmap()[0] == kBitmap[0]);
            SuccessOrQuit(ram625.SyncToStrideBoundary(targetBoundary + drift, 0));

            SuccessOrQuit(ram1250.SyncToStrideBoundary(targetBoundary + drift, (drift == 0) ? 0 : kMaxDrift));
            VerifyOrQuit(ram1250.GetStartTime() == kBaseStartTime + drift);
            VerifyOrQuit(ram1250.GetSlotDuration() == RadioAvailability::kSlotDuration1250Usec);
            VerifyOrQuit(ram1250.GetBitLength() == 8);
            VerifyOrQuit(ram1250.GetBitmap()[0] == kBitmap[0]);
            SuccessOrQuit(ram1250.SyncToStrideBoundary(targetBoundary + drift, 0));

            SuccessOrQuit(slw.SyncToStrideBoundary(targetBoundary + drift, (drift == 0) ? 0 : kMaxDrift));
            VerifyOrQuit(slw.GetStartTime() == kBaseStartTime + drift);
            VerifyOrQuit(slw.GetPeriod() == 16);
            VerifyOrQuit(slw.GetPhase() == 3);
            SuccessOrQuit(slw.SyncToStrideBoundary(targetBoundary + drift, 0));

            // Negative drift (`targetBoundary - drift`).
            SuccessOrQuit(ram625.Init(kBaseStartTime, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
            SuccessOrQuit(ram1250.Init(kBaseStartTime, RadioAvailability::kSlotDuration1250Usec, 8, kBitmap));
            SuccessOrQuit(slw.Init(kBaseStartTime, 16, 3, 2, 1));

            SuccessOrQuit(ram625.SyncToStrideBoundary(targetBoundary - drift, (drift == 0) ? 0 : kMaxDrift));
            VerifyOrQuit(ram625.GetStartTime() == kBaseStartTime - drift);
            SuccessOrQuit(ram625.SyncToStrideBoundary(targetBoundary - drift, 0));

            SuccessOrQuit(ram1250.SyncToStrideBoundary(targetBoundary - drift, (drift == 0) ? 0 : kMaxDrift));
            VerifyOrQuit(ram1250.GetStartTime() == kBaseStartTime - drift);
            SuccessOrQuit(ram1250.SyncToStrideBoundary(targetBoundary - drift, 0));

            SuccessOrQuit(slw.SyncToStrideBoundary(targetBoundary - drift, (drift == 0) ? 0 : kMaxDrift));
            VerifyOrQuit(slw.GetStartTime() == kBaseStartTime - drift);
            SuccessOrQuit(slw.SyncToStrideBoundary(targetBoundary - drift, 0));
        }

        // Drift exceeding `kMaxDrift` must fail and leave `mStartTime` unchanged.
        {
            RadioAvailability ram;

            SuccessOrQuit(ram.Init(kBaseStartTime, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
            VerifyOrQuit(ram.SyncToStrideBoundary(targetBoundary + kMaxDrift + 1, kMaxDrift) == kErrorInvalidArgs);
            VerifyOrQuit(ram.GetStartTime() == kBaseStartTime);

            VerifyOrQuit(ram.SyncToStrideBoundary(targetBoundary - kMaxDrift - 1, kMaxDrift) == kErrorInvalidArgs);
            VerifyOrQuit(ram.GetStartTime() == kBaseStartTime);

            VerifyOrQuit(ram.SyncToStrideBoundary(targetBoundary + kStrideDur / 2, kMaxDrift) == kErrorInvalidArgs);
            VerifyOrQuit(ram.GetStartTime() == kBaseStartTime);
        }
    }

    // Midpoint tie-breaking for 10 ms stride (`5000` snaps forward `+5000`, `5001` snaps backward `-4999`).
    {
        RadioAvailability ram;

        SuccessOrQuit(ram.Init(kBaseStartTime, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(ram.SyncToStrideBoundary(kBaseStartTime + 5000, 5000));
        VerifyOrQuit(ram.GetStartTime() == kBaseStartTime + 5000);

        SuccessOrQuit(ram.Init(kBaseStartTime, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(ram.SyncToStrideBoundary(kBaseStartTime + 5001, 4999));
        VerifyOrQuit(ram.GetStartTime() == kBaseStartTime - 4999);
    }

    // Near-zero underflow protection when shifting `mStartTime` backward.
    {
        RadioAvailability ram;

        SuccessOrQuit(ram.Init(20, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        VerifyOrQuit(ram.SyncToStrideBoundary(20 + kStrideDur - 50, 100) == kErrorInvalidArgs);
        VerifyOrQuit(ram.GetStartTime() == 20);

        // `aStrideBoundary = 1000` with `mStartTime = 8000` has `distToPrev = 3000 < distToNext = 7000`,
        // so it shifts `mStartTime` forward to `11000` (`11000 - 10000 == 1000`).
        SuccessOrQuit(ram.Init(8000, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        VerifyOrQuit(ram.SyncToStrideBoundary(1000, 2999) == kErrorInvalidArgs);
        VerifyOrQuit(ram.GetStartTime() == 8000);
        SuccessOrQuit(ram.SyncToStrideBoundary(1000, 3000));
        VerifyOrQuit(ram.GetStartTime() == 11000);
        SuccessOrQuit(ram.SyncToStrideBoundary(1000, 0));
    }

    // Near-`UINT64_MAX` overflow protection.
    {
        static const uint64_t kMaxTime = NumericLimits<uint64_t>::kMax;

        RadioAvailability ram;

        SuccessOrQuit(ram.Init(kMaxTime - 10, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        VerifyOrQuit(ram.SyncToStrideBoundary(kMaxTime - 10 - kStrideDur + 50, 100) == kErrorInvalidArgs);
        VerifyOrQuit(ram.GetStartTime() == kMaxTime - 10);

        // `aStrideBoundary = kMaxTime - 1000` with `mStartTime = kMaxTime - 8000` has `distToNext = 3000 < distToPrev
        // = 7000`, so it shifts `mStartTime` backward to `kMaxTime - 11000` (`(kMaxTime - 11000) + 10000 == kMaxTime -
        // 1000`).
        SuccessOrQuit(ram.Init(kMaxTime - 8000, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        VerifyOrQuit(ram.SyncToStrideBoundary(kMaxTime - 1000, 2999) == kErrorInvalidArgs);
        VerifyOrQuit(ram.GetStartTime() == kMaxTime - 8000);
        SuccessOrQuit(ram.SyncToStrideBoundary(kMaxTime - 1000, 3000));
        VerifyOrQuit(ram.GetStartTime() == kMaxTime - 11000);
        SuccessOrQuit(ram.SyncToStrideBoundary(kMaxTime - 1000, 0));
    }

    printf("TestSlotGridSyncToStrideBoundary() passed\n");
}

void TestSlotGridIsAlignedWith(void)
{
    static const uint8_t  kBitmapA[]     = {0xaa};
    static const uint8_t  kBitmapB[]     = {0x0f, 0xf0};
    static const uint64_t kSlotDur       = SlotGrid::kSlotDuration;
    static const uint64_t kBaseStartTime = 500123;
    static const uint64_t kFwdShifts[]   = {1, 5, 15, 16, 17, 48, 1000};
    static const uint64_t kBwdShifts[]   = {1, 5, 15, 16, 17, 48, 100};
    static const uint64_t kBadOffsets[]  = {1, kSlotDur / 2, kSlotDur - 1, 3 * kSlotDur + 1, 5 * kSlotDur - 1};

    RadioAvailability ramA;
    RadioAvailability ramB;
    ListenSchedule    slw;

    SuccessOrQuit(ramA.Init(kBaseStartTime, RadioAvailability::kSlotDuration625Usec, 8, kBitmapA));

    // Same start time (including across different subclasses, RAM slot durations, and bitmaps/periods).
    SuccessOrQuit(ramB.Init(kBaseStartTime, RadioAvailability::kSlotDuration1250Usec, 16, kBitmapB));
    SuccessOrQuit(slw.Init(kBaseStartTime, 20, 3, 2, 1));
    VerifyOrQuit(ramA.IsSlotGridAlignedWith(ramA));
    VerifyOrQuit(ramA.IsSlotGridAlignedWith(ramB));
    VerifyOrQuit(ramB.IsSlotGridAlignedWith(ramA));
    VerifyOrQuit(ramA.IsSlotGridAlignedWith(slw));
    VerifyOrQuit(slw.IsSlotGridAlignedWith(ramA));
    VerifyOrQuit(ramA.IsStrideAlignedWith(ramA));
    VerifyOrQuit(ramA.IsStrideAlignedWith(ramB));
    VerifyOrQuit(ramB.IsStrideAlignedWith(ramA));
    VerifyOrQuit(ramA.IsStrideAlignedWith(slw));
    VerifyOrQuit(slw.IsStrideAlignedWith(ramA));

    // Aligned forward shifts.
    for (uint64_t shift : kFwdShifts)
    {
        bool strideAligned = ((shift % SlotGrid::kStrideSlots) == 0);

        SuccessOrQuit(slw.Init(kBaseStartTime + shift * kSlotDur, 10, 0, 1, 0));
        VerifyOrQuit(ramA.IsSlotGridAlignedWith(slw));
        VerifyOrQuit(slw.IsSlotGridAlignedWith(ramA));
        VerifyOrQuit(ramA.IsStrideAlignedWith(slw) == strideAligned);
        VerifyOrQuit(slw.IsStrideAlignedWith(ramA) == strideAligned);
    }

    // Aligned backward shifts.
    for (uint64_t shift : kBwdShifts)
    {
        bool strideAligned = ((shift % SlotGrid::kStrideSlots) == 0);

        SuccessOrQuit(slw.Init(kBaseStartTime - shift * kSlotDur, 10, 0, 1, 0));
        VerifyOrQuit(ramA.IsSlotGridAlignedWith(slw));
        VerifyOrQuit(slw.IsSlotGridAlignedWith(ramA));
        VerifyOrQuit(ramA.IsStrideAlignedWith(slw) == strideAligned);
        VerifyOrQuit(slw.IsStrideAlignedWith(ramA) == strideAligned);
    }

    // Unaligned forward and backward offsets.
    for (uint64_t offset : kBadOffsets)
    {
        SuccessOrQuit(slw.Init(kBaseStartTime + offset, 10, 0, 1, 0));
        VerifyOrQuit(!ramA.IsSlotGridAlignedWith(slw));
        VerifyOrQuit(!slw.IsSlotGridAlignedWith(ramA));
        VerifyOrQuit(!ramA.IsStrideAlignedWith(slw));
        VerifyOrQuit(!slw.IsStrideAlignedWith(ramA));

        SuccessOrQuit(slw.Init(kBaseStartTime - offset, 10, 0, 1, 0));
        VerifyOrQuit(!ramA.IsSlotGridAlignedWith(slw));
        VerifyOrQuit(!slw.IsSlotGridAlignedWith(ramA));
        VerifyOrQuit(!ramA.IsStrideAlignedWith(slw));
        VerifyOrQuit(!slw.IsStrideAlignedWith(ramA));
    }

    // Start time at 0 with a large aligned offset (1000000 slots = 62500 strides).
    SuccessOrQuit(ramB.Init(0, RadioAvailability::kSlotDuration625Usec, 8, kBitmapA));
    SuccessOrQuit(slw.Init(1000000 * kSlotDur, 10, 0, 1, 0));
    VerifyOrQuit(ramB.IsSlotGridAlignedWith(slw));
    VerifyOrQuit(slw.IsSlotGridAlignedWith(ramB));
    VerifyOrQuit(ramB.IsStrideAlignedWith(slw));
    VerifyOrQuit(slw.IsStrideAlignedWith(ramB));

    SuccessOrQuit(slw.Init(1000000 * kSlotDur + 1, 10, 0, 1, 0));
    VerifyOrQuit(!ramB.IsSlotGridAlignedWith(slw));
    VerifyOrQuit(!slw.IsSlotGridAlignedWith(ramB));
    VerifyOrQuit(!ramB.IsStrideAlignedWith(slw));
    VerifyOrQuit(!slw.IsStrideAlignedWith(ramB));

    // Slot-aligned but not stride-aligned offset (1 slot past a stride boundary).
    SuccessOrQuit(slw.Init(1000001 * kSlotDur, 10, 0, 1, 0));
    VerifyOrQuit(ramB.IsSlotGridAlignedWith(slw));
    VerifyOrQuit(slw.IsSlotGridAlignedWith(ramB));
    VerifyOrQuit(!ramB.IsStrideAlignedWith(slw));
    VerifyOrQuit(!slw.IsStrideAlignedWith(ramB));

    printf("TestSlotGridIsAlignedWith() passed\n");
}

static Error               sRadioAvailabilityError = kErrorNotImplemented;
static Radio::Availability sRadioAvailability;

extern "C" otError otPlatRadioGetAvailability(otInstance *aInstance, otRadioAvailability *aAvailability)
{
    OT_UNUSED_VARIABLE(aInstance);

    if (sRadioAvailabilityError == kErrorNone)
    {
        *aAvailability = sRadioAvailability;
    }

    return sRadioAvailabilityError;
}

void TestLocalRadioAvailability(void)
{
    static const uint8_t kZeroBitmap[RadioAvailability::kMaxBitmapSize] = {0};

    Instance               *instance;
    LocalRadioAvailability *localAvail;

    sRadioAvailabilityError = kErrorNotImplemented;
    ClearAllBytes(sRadioAvailability);

    instance = testInitInstance();
    VerifyOrQuit(instance != nullptr);

    localAvail = &instance->Get<LocalRadioAvailability>();
    VerifyOrQuit(!localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(memcmp(localAvail->GetPreferredBitmap(), kZeroBitmap, sizeof(kZeroBitmap)) == 0);

    // Update with a valid schedule; `IsPreferredAt()` treats a slot as preferred only when set in both bitmaps.
    // Available: 0xf0 = 1111_0000 (slots 0..3 available, 4..7 unavailable)
    // Preferred: 0xaa = 1010_1010 -> effective preferred slots: 0 and 2 (0xa0)
    sRadioAvailabilityError               = kErrorNone;
    sRadioAvailability.mStartTime         = 10000;
    sRadioAvailability.mSlotDuration      = OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US;
    sRadioAvailability.mNumSlots          = 8;
    sRadioAvailability.mAvailableSlots[0] = 0xf0;
    sRadioAvailability.mPreferredSlots[0] = 0xaa;

    otPlatRadioAvailabilityUpdated(instance);

    VerifyOrQuit(localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(localAvail->GetAvailability().GetStartTime() == 10000);
    VerifyOrQuit(localAvail->GetAvailability().GetSlotDuration() == RadioAvailability::kSlotDuration625Usec);
    VerifyOrQuit(localAvail->GetAvailability().GetBitLength() == 8);
    VerifyOrQuit(localAvail->GetAvailability().GetBitmap()[0] == 0xf0);
    VerifyOrQuit(localAvail->GetPreferredBitmap()[0] == 0xaa);

    VerifyOrQuit(localAvail->IsPreferredAt(10000));
    VerifyOrQuit(!localAvail->IsPreferredAt(10000 + 625));
    VerifyOrQuit(localAvail->IsPreferredAt(10000 + 2 * 625));
    VerifyOrQuit(!localAvail->IsPreferredAt(10000 + 4 * 625));
    VerifyOrQuit(!localAvail->IsPreferredAt(10000 + 5 * 625));

    // Invalid schedule (bit length too large) should keep previous cached values.
    sRadioAvailability.mNumSlots = RadioAvailability::kMaxBitmapLength + 1;
    otPlatRadioAvailabilityUpdated(instance);

    VerifyOrQuit(localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(localAvail->GetAvailability().GetBitLength() == 8);
    VerifyOrQuit(localAvail->GetAvailability().GetBitmap()[0] == 0xf0);
    VerifyOrQuit(localAvail->GetPreferredBitmap()[0] == 0xaa);

    // Invalid `mSlotDuration` (including out-of-`uint8_t`-range values that would alias on narrowing) should keep
    // previous cached values.
    sRadioAvailability.mSlotDuration = static_cast<otRadioAvailabilitySlotDuration>(2);
    sRadioAvailability.mNumSlots     = 8;
    otPlatRadioAvailabilityUpdated(instance);

    VerifyOrQuit(localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(localAvail->GetAvailability().GetSlotDuration() == RadioAvailability::kSlotDuration625Usec);
    VerifyOrQuit(localAvail->GetAvailability().GetBitLength() == 8);
    VerifyOrQuit(localAvail->GetAvailability().GetBitmap()[0] == 0xf0);
    VerifyOrQuit(localAvail->GetPreferredBitmap()[0] == 0xaa);

    sRadioAvailability.mSlotDuration = static_cast<otRadioAvailabilitySlotDuration>(0x101);
    otPlatRadioAvailabilityUpdated(instance);

    VerifyOrQuit(localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(localAvail->GetAvailability().GetSlotDuration() == RadioAvailability::kSlotDuration625Usec);
    VerifyOrQuit(localAvail->GetAvailability().GetBitLength() == 8);
    VerifyOrQuit(localAvail->GetAvailability().GetBitmap()[0] == 0xf0);
    VerifyOrQuit(localAvail->GetPreferredBitmap()[0] == 0xaa);

    // Invalid schedule (total duration > `kMaxDuration` for 1250 us slots) should keep previous cached values.
    sRadioAvailability.mSlotDuration = OT_RADIO_AVAILABILITY_SLOT_DURATION_1250_US;
    sRadioAvailability.mNumSlots     = 49; // 49 * 1250 = 61250 us > 60000 us
    otPlatRadioAvailabilityUpdated(instance);

    VerifyOrQuit(localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(localAvail->GetAvailability().GetSlotDuration() == RadioAvailability::kSlotDuration625Usec);
    VerifyOrQuit(localAvail->GetAvailability().GetBitLength() == 8);

    // Exact max duration (`48 * 1250 = 60000 us`) should succeed.
    sRadioAvailability.mNumSlots = 48;
    otPlatRadioAvailabilityUpdated(instance);

    VerifyOrQuit(localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(localAvail->GetAvailability().GetSlotDuration() == RadioAvailability::kSlotDuration1250Usec);
    VerifyOrQuit(localAvail->GetAvailability().GetBitLength() == 48);

    // `mNumSlots == 0` resets schedule and clears `mPreferredBitmap`.
    sRadioAvailability.mNumSlots = 0;
    otPlatRadioAvailabilityUpdated(instance);

    VerifyOrQuit(!localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(localAvail->IsPreferredAt(10000));
    VerifyOrQuit(memcmp(localAvail->GetPreferredBitmap(), kZeroBitmap, sizeof(kZeroBitmap)) == 0);

    // Error from `otPlatRadioGetAvailability()` after a valid schedule clears schedule and `mPreferredBitmap`.
    sRadioAvailability.mSlotDuration = OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US;
    sRadioAvailability.mNumSlots     = 8;
    otPlatRadioAvailabilityUpdated(instance);
    VerifyOrQuit(localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(localAvail->GetPreferredBitmap()[0] == 0xaa);

    sRadioAvailabilityError = kErrorFailed;
    otPlatRadioAvailabilityUpdated(instance);

    VerifyOrQuit(!localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(memcmp(localAvail->GetPreferredBitmap(), kZeroBitmap, sizeof(kZeroBitmap)) == 0);

    testFreeInstance(instance);

    // `AfterInit()` loads a schedule already available during `testInitInstance()`.
    sRadioAvailabilityError               = kErrorNone;
    sRadioAvailability.mStartTime         = 20000;
    sRadioAvailability.mSlotDuration      = OT_RADIO_AVAILABILITY_SLOT_DURATION_1250_US;
    sRadioAvailability.mNumSlots          = 8;
    sRadioAvailability.mAvailableSlots[0] = 0xf0;
    sRadioAvailability.mPreferredSlots[0] = 0xaa;

    instance = testInitInstance();
    VerifyOrQuit(instance != nullptr);

    localAvail = &instance->Get<LocalRadioAvailability>();
    VerifyOrQuit(localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(localAvail->GetAvailability().GetStartTime() == 20000);
    VerifyOrQuit(localAvail->GetAvailability().GetSlotDuration() == RadioAvailability::kSlotDuration1250Usec);
    VerifyOrQuit(localAvail->GetAvailability().GetBitLength() == 8);
    VerifyOrQuit(localAvail->GetAvailability().GetBitmap()[0] == 0xf0);
    VerifyOrQuit(localAvail->GetPreferredBitmap()[0] == 0xaa);

    VerifyOrQuit(localAvail->IsPreferredAt(20000));
    VerifyOrQuit(localAvail->IsPreferredAt(20000 + 625));
    VerifyOrQuit(!localAvail->IsPreferredAt(20000 + 1250));
    VerifyOrQuit(localAvail->IsPreferredAt(20000 + 2 * 1250));
    VerifyOrQuit(!localAvail->IsPreferredAt(20000 + 4 * 1250));

    // Non-byte-aligned `mNumSlots` clears unused trailing bits and remaining bytes in both bitmaps.
    memset(sRadioAvailability.mAvailableSlots, 0xff, sizeof(sRadioAvailability.mAvailableSlots));
    memset(sRadioAvailability.mPreferredSlots, 0xff, sizeof(sRadioAvailability.mPreferredSlots));
    sRadioAvailability.mSlotDuration = OT_RADIO_AVAILABILITY_SLOT_DURATION_625_US;
    sRadioAvailability.mNumSlots     = 13;
    otPlatRadioAvailabilityUpdated(instance);

    VerifyOrQuit(localAvail->GetAvailability().IsSpecified());
    VerifyOrQuit(localAvail->GetAvailability().GetBitLength() == 13);
    VerifyOrQuit(localAvail->GetAvailability().GetBitmap()[0] == 0xff);
    VerifyOrQuit(localAvail->GetAvailability().GetBitmap()[1] == 0xf8);
    VerifyOrQuit(memcmp(localAvail->GetAvailability().GetBitmap() + 2, kZeroBitmap, sizeof(kZeroBitmap) - 2) == 0);
    VerifyOrQuit(localAvail->GetPreferredBitmap()[0] == 0xff);
    VerifyOrQuit(localAvail->GetPreferredBitmap()[1] == 0xf8);
    VerifyOrQuit(memcmp(localAvail->GetPreferredBitmap() + 2, kZeroBitmap, sizeof(kZeroBitmap) - 2) == 0);

    testFreeInstance(instance);

    printf("TestLocalRadioAvailability() passed\n");
}

void TestListenScheduleInit(void)
{
    ListenSchedule schedule;

    VerifyOrQuit(!schedule.IsSpecified());
    VerifyOrQuit(schedule.GetStartTime() == 0);
    VerifyOrQuit(schedule.GetPeriod() == 0);
    VerifyOrQuit(schedule.GetPhase() == 0);
    VerifyOrQuit(schedule.GetMinDuration() == 0);
    VerifyOrQuit(schedule.GetExtendedDuration() == 0);
    VerifyOrQuit(schedule.DetermineListenDuration() == TimeWindow::kMaxDuration);

    // Valid initialization.
    SuccessOrQuit(schedule.Init(100000, 320, 45, 2, 8));
    VerifyOrQuit(schedule.IsSpecified());
    VerifyOrQuit(schedule.GetStartTime() == 100000);
    VerifyOrQuit(SlotGrid::SlotsToUsec(0) == 0);
    VerifyOrQuit(SlotGrid::SlotsToUsec(10) == 6250);
    VerifyOrQuit(SlotGrid::SlotsToUsec(65535) == 65535U * 625U);
    VerifyOrQuit(schedule.GetPeriod() == 320);
    VerifyOrQuit(schedule.GetPhase() == 45);
    VerifyOrQuit(schedule.GetMinDuration() == 2);
    VerifyOrQuit(schedule.GetExtendedDuration() == 8);
    VerifyOrQuit(schedule.DetermineListenDuration() == (2 + 8) * 625);

    // Phase larger than or equal to period is reduced modulo period; extended duration 0 means unconstrained.
    SuccessOrQuit(schedule.Init(250000, 100, 245, 1, 0));
    VerifyOrQuit(schedule.IsSpecified());
    VerifyOrQuit(schedule.GetPeriod() == 100);
    VerifyOrQuit(schedule.GetPhase() == 45);
    VerifyOrQuit(schedule.DetermineListenDuration() == TimeWindow::kMaxDuration);

    SuccessOrQuit(schedule.Init(250000, 100, 100, 1, 0));
    VerifyOrQuit(schedule.IsSpecified());
    VerifyOrQuit(schedule.GetPeriod() == 100);
    VerifyOrQuit(schedule.GetPhase() == 0);
    VerifyOrQuit(schedule.DetermineListenDuration() == TimeWindow::kMaxDuration);

    // Minimum (`1`) and maximum (`65535`) non-zero period boundaries.
    SuccessOrQuit(schedule.Init(1000, 1, 50, 1, 1));
    VerifyOrQuit(schedule.IsSpecified());
    VerifyOrQuit(schedule.GetPeriod() == 1);
    VerifyOrQuit(schedule.GetPhase() == 0);
    VerifyOrQuit(schedule.DetermineListenDuration() == 2 * 625);

    SuccessOrQuit(schedule.Init(1000, NumericLimits<uint16_t>::kMax, NumericLimits<uint16_t>::kMax, 1, 1));
    VerifyOrQuit(schedule.IsSpecified());
    VerifyOrQuit(schedule.GetPeriod() == NumericLimits<uint16_t>::kMax);
    VerifyOrQuit(schedule.GetPhase() == 0);

    SuccessOrQuit(schedule.Init(1000, NumericLimits<uint16_t>::kMax, NumericLimits<uint16_t>::kMax - 1, 1, 1));
    VerifyOrQuit(schedule.IsSpecified());
    VerifyOrQuit(schedule.GetPeriod() == NumericLimits<uint16_t>::kMax);
    VerifyOrQuit(schedule.GetPhase() == NumericLimits<uint16_t>::kMax - 1);

    // Boundary valid values.
    SuccessOrQuit(
        schedule.Init(200000, 100, 99, ListenSchedule::kMaxMinDuration, ListenSchedule::kMaxExtendedDuration));
    VerifyOrQuit(schedule.IsSpecified());
    VerifyOrQuit(schedule.GetStartTime() == 200000);
    VerifyOrQuit(schedule.GetPeriod() == 100);
    VerifyOrQuit(schedule.GetPhase() == 99);
    VerifyOrQuit(schedule.GetMinDuration() == ListenSchedule::kMaxMinDuration);
    VerifyOrQuit(schedule.GetExtendedDuration() == ListenSchedule::kMaxExtendedDuration);
    VerifyOrQuit(schedule.DetermineListenDuration() ==
                 (ListenSchedule::kMaxMinDuration + ListenSchedule::kMaxExtendedDuration) * 625);

    // Invalid parameters must return kErrorInvalidArgs and leave `schedule` unchanged.
    VerifyOrQuit(schedule.Init(300000, 100, 0, 0, 0) == kErrorInvalidArgs);
    VerifyOrQuit(schedule.Init(300000, 100, 0, 0, 5) == kErrorInvalidArgs);
    VerifyOrQuit(schedule.Init(300000, 100, 0, ListenSchedule::kMaxMinDuration + 1, 0) == kErrorInvalidArgs);
    VerifyOrQuit(schedule.Init(300000, 100, 0, NumericLimits<uint8_t>::kMax, 0) == kErrorInvalidArgs);
    VerifyOrQuit(schedule.Init(300000, 100, 0, 1, ListenSchedule::kMaxExtendedDuration + 1) == kErrorInvalidArgs);
    VerifyOrQuit(schedule.Init(300000, 100, 0, 1, NumericLimits<uint8_t>::kMax) == kErrorInvalidArgs);

    VerifyOrQuit(schedule.GetStartTime() == 200000);
    VerifyOrQuit(schedule.GetPeriod() == 100);
    VerifyOrQuit(schedule.GetPhase() == 99);
    VerifyOrQuit(schedule.GetMinDuration() == ListenSchedule::kMaxMinDuration);
    VerifyOrQuit(schedule.GetExtendedDuration() == ListenSchedule::kMaxExtendedDuration);

    // Zero period clears the schedule and ignores all other parameters.
    SuccessOrQuit(schedule.Init(300000, 0, 500, 0, 200));
    VerifyOrQuit(!schedule.IsSpecified());
    VerifyOrQuit(schedule.GetStartTime() == 0);
    VerifyOrQuit(schedule.GetPeriod() == 0);
    VerifyOrQuit(schedule.GetPhase() == 0);
    VerifyOrQuit(schedule.GetMinDuration() == 0);
    VerifyOrQuit(schedule.GetExtendedDuration() == 0);
    VerifyOrQuit(schedule.DetermineListenDuration() == TimeWindow::kMaxDuration);

    // Verify `Init(const Info &)` and `CopyTo(Info &)`.
    {
        ListenSchedule::Info info;
        ListenSchedule::Info outInfo;

        ClearAllBytes(info);
        info.mStartTime        = 500000;
        info.mPeriod           = 80;
        info.mPhase            = 165;
        info.mMinDuration      = 4;
        info.mExtendedDuration = 6;

        SuccessOrQuit(schedule.Init(info));
        VerifyOrQuit(schedule.IsSpecified());
        VerifyOrQuit(schedule.GetStartTime() == 500000);
        VerifyOrQuit(schedule.GetPeriod() == 80);
        VerifyOrQuit(schedule.GetPhase() == 5);
        VerifyOrQuit(schedule.GetMinDuration() == 4);
        VerifyOrQuit(schedule.GetExtendedDuration() == 6);

        schedule.CopyTo(outInfo);
        VerifyOrQuit(outInfo.mStartTime == 500000);
        VerifyOrQuit(outInfo.mPeriod == 80);
        VerifyOrQuit(outInfo.mPhase == 5);
        VerifyOrQuit(outInfo.mMinDuration == 4);
        VerifyOrQuit(outInfo.mExtendedDuration == 6);

        // Invalid `Info` must return `kErrorInvalidArgs` and leave `schedule` unchanged.
        info.mMinDuration = 0;
        VerifyOrQuit(schedule.Init(info) == kErrorInvalidArgs);
        VerifyOrQuit(schedule.GetStartTime() == 500000);
        VerifyOrQuit(schedule.GetPeriod() == 80);
        VerifyOrQuit(schedule.GetPhase() == 5);
        VerifyOrQuit(schedule.GetMinDuration() == 4);
        VerifyOrQuit(schedule.GetExtendedDuration() == 6);

        // Zero-period `Info` clears the schedule, and `CopyTo()` clears `outInfo`.
        info.mPeriod = 0;
        SuccessOrQuit(schedule.Init(info));
        VerifyOrQuit(!schedule.IsSpecified());

        schedule.CopyTo(outInfo);
        VerifyOrQuit(outInfo.mStartTime == 0);
        VerifyOrQuit(outInfo.mPeriod == 0);
        VerifyOrQuit(outInfo.mPhase == 0);
        VerifyOrQuit(outInfo.mMinDuration == 0);
        VerifyOrQuit(outInfo.mExtendedDuration == 0);
    }

    // Re-initialize and then `Clear()`.
    SuccessOrQuit(schedule.Init(200000, 100, 45, 4, 6));
    VerifyOrQuit(schedule.IsSpecified());
    schedule.Clear();
    VerifyOrQuit(!schedule.IsSpecified());
    VerifyOrQuit(schedule.GetStartTime() == 0);
    VerifyOrQuit(schedule.GetPeriod() == 0);
    VerifyOrQuit(schedule.GetPhase() == 0);
    VerifyOrQuit(schedule.GetMinDuration() == 0);
    VerifyOrQuit(schedule.GetExtendedDuration() == 0);
    VerifyOrQuit(schedule.DetermineListenDuration() == TimeWindow::kMaxDuration);

    printf("TestListenScheduleInit() passed\n");
}

void TestListenScheduleFindNextListenWindow(void)
{
    static constexpr uint64_t kStartTime = 500000ULL;
    static constexpr uint64_t kSlotDur   = SlotGrid::kSlotDuration;
    static constexpr uint16_t kPeriod    = 10;
    static constexpr uint16_t kPhase     = 3;

    // Unspecified schedule -> unbounded window starting at query time.
    {
        ListenSchedule schedule;
        TimeWindow     window;

        schedule.FindNextListenWindow(0, window);
        VerifyOrQuit(window.GetStartTime() == 0);
        VerifyOrQuit(window.IsUnbounded());

        schedule.FindNextListenWindow(123456ULL, window);
        VerifyOrQuit(window.GetStartTime() == 123456ULL);
        VerifyOrQuit(window.IsUnbounded());

        schedule.FindNextListenWindow(Radio::kMaxTime64, window);
        VerifyOrQuit(window.GetStartTime() == Radio::kMaxTime64);
        VerifyOrQuit(window.IsUnbounded());
    }

    {
        ListenSchedule bounded;
        ListenSchedule unbounded;
        TimeWindow     window;

        SuccessOrQuit(bounded.Init(kStartTime, kPeriod, kPhase, 2, 4));
        SuccessOrQuit(unbounded.Init(kStartTime, kPeriod, kPhase, 2, 0));

        // 1. Query on exact phase slot boundary (cycle 0, cycle +2, cycle -1).
        bounded.FindNextListenWindow(kStartTime + kPhase * kSlotDur, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + kPhase * kSlotDur);
        VerifyOrQuit(window.GetDuration() == 6 * kSlotDur);
        VerifyOrQuit(!window.IsUnbounded());

        unbounded.FindNextListenWindow(kStartTime + kPhase * kSlotDur, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + kPhase * kSlotDur);
        VerifyOrQuit(window.IsUnbounded());

        bounded.FindNextListenWindow(kStartTime + (2 * kPeriod + kPhase) * kSlotDur, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + (2 * kPeriod + kPhase) * kSlotDur);
        VerifyOrQuit(window.GetDuration() == 6 * kSlotDur);

        bounded.FindNextListenWindow(kStartTime - (kPeriod - kPhase) * kSlotDur, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime - (kPeriod - kPhase) * kSlotDur);
        VerifyOrQuit(window.GetDuration() == 6 * kSlotDur);

        // 2. Query mid-slot inside the phase slot -> advances to next cycle's phase slot.
        bounded.FindNextListenWindow(kStartTime + kPhase * kSlotDur + 1, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + (kPeriod + kPhase) * kSlotDur);
        VerifyOrQuit(window.GetDuration() == 6 * kSlotDur);

        bounded.FindNextListenWindow(kStartTime + (kPhase + 1) * kSlotDur - 1, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + (kPeriod + kPhase) * kSlotDur);

        // 3. Query before phase within cycle (on boundary and mid-slot).
        bounded.FindNextListenWindow(kStartTime, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + kPhase * kSlotDur);

        bounded.FindNextListenWindow(kStartTime + (kPhase - 1) * kSlotDur + 100, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + kPhase * kSlotDur);

        // 4. Query after phase within cycle (on boundary and mid-slot) -> wraps to next cycle.
        bounded.FindNextListenWindow(kStartTime + (kPhase + 1) * kSlotDur, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + (kPeriod + kPhase) * kSlotDur);

        bounded.FindNextListenWindow(kStartTime + (kPeriod - 1) * kSlotDur + 50, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + (kPeriod + kPhase) * kSlotDur);

        // 5. Query before `kStartTime` (aligned, mid-slot, at 0, and with non-slot-aligned start time).
        bounded.FindNextListenWindow(kStartTime - 1, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + kPhase * kSlotDur);

        bounded.FindNextListenWindow(kStartTime - (kPeriod - kPhase + 1) * kSlotDur + 100, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime - (kPeriod - kPhase) * kSlotDur);

        bounded.FindNextListenWindow(kStartTime - (kPeriod - kPhase) * kSlotDur + 1, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + kPhase * kSlotDur);

        bounded.FindNextListenWindow(kStartTime - (kPeriod - kPhase - 1) * kSlotDur + 100, window);
        VerifyOrQuit(window.GetStartTime() == kStartTime + kPhase * kSlotDur);

        bounded.FindNextListenWindow(0, window);
        VerifyOrQuit(window.GetStartTime() < kPeriod * kSlotDur);
        VerifyOrQuit(((kStartTime - window.GetStartTime()) % (kPeriod * kSlotDur)) == (kPeriod - kPhase) * kSlotDur);
        VerifyOrQuit(window.GetDuration() == 6 * kSlotDur);

        {
            static constexpr uint64_t kUnalignedStartTime = 500123ULL;

            ListenSchedule unaligned;

            SuccessOrQuit(unaligned.Init(kUnalignedStartTime, kPeriod, kPhase, 2, 4));
            unaligned.FindNextListenWindow(0, window);
            VerifyOrQuit(window.GetStartTime() == 123 + kPhase * kSlotDur);
            VerifyOrQuit(window.GetDuration() == 6 * kSlotDur);
        }

        // 6. Phase 0 and last-slot (`kPeriod - 1`) edge cases.
        {
            ListenSchedule phaseZero;
            ListenSchedule phaseLast;

            SuccessOrQuit(phaseZero.Init(kStartTime, kPeriod, 0, 1, 1));

            phaseZero.FindNextListenWindow(kStartTime, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime);
            VerifyOrQuit(window.GetDuration() == 2 * kSlotDur);

            phaseZero.FindNextListenWindow(kStartTime + 1, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime + kPeriod * kSlotDur);

            phaseZero.FindNextListenWindow(kStartTime - 1, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime);

            SuccessOrQuit(phaseLast.Init(kStartTime, kPeriod, kPeriod - 1, 1, 1));

            phaseLast.FindNextListenWindow(kStartTime + (kPeriod - 1) * kSlotDur, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime + (kPeriod - 1) * kSlotDur);
            VerifyOrQuit(window.GetDuration() == 2 * kSlotDur);

            phaseLast.FindNextListenWindow(kStartTime + (kPeriod - 1) * kSlotDur + 1, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime + (2 * kPeriod - 1) * kSlotDur);

            phaseLast.FindNextListenWindow(kStartTime - 1, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime + (kPeriod - 1) * kSlotDur);

            phaseLast.FindNextListenWindow(kStartTime - kSlotDur, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime - kSlotDur);
        }

        // 7. Start time 0 edge cases.
        {
            ListenSchedule zeroStart;

            SuccessOrQuit(zeroStart.Init(0, kPeriod, 0, 1, 2));

            zeroStart.FindNextListenWindow(0, window);
            VerifyOrQuit(window.GetStartTime() == 0);
            VerifyOrQuit(window.GetDuration() == 3 * kSlotDur);

            zeroStart.FindNextListenWindow(1, window);
            VerifyOrQuit(window.GetStartTime() == kPeriod * kSlotDur);

            SuccessOrQuit(zeroStart.Init(0, kPeriod, kPhase, 1, 2));

            zeroStart.FindNextListenWindow(0, window);
            VerifyOrQuit(window.GetStartTime() == kPhase * kSlotDur);

            zeroStart.FindNextListenWindow(1, window);
            VerifyOrQuit(window.GetStartTime() == kPhase * kSlotDur);
        }

        // 8. Extreme period edge cases (`1` and `NumericLimits<uint16_t>::kMax`).
        {
            static constexpr uint16_t kMaxPeriod = NumericLimits<uint16_t>::kMax;

            ListenSchedule unitPeriod;
            ListenSchedule maxPeriod;

            SuccessOrQuit(unitPeriod.Init(kStartTime, 1, 0, 1, 1));

            unitPeriod.FindNextListenWindow(kStartTime, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime);
            VerifyOrQuit(window.GetDuration() == 2 * kSlotDur);

            unitPeriod.FindNextListenWindow(kStartTime + 1, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime + kSlotDur);

            unitPeriod.FindNextListenWindow(kStartTime + kSlotDur - 1, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime + kSlotDur);

            unitPeriod.FindNextListenWindow(kStartTime - 1, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime);

            unitPeriod.FindNextListenWindow(kStartTime - kSlotDur, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime - kSlotDur);

            // Max period with phase 0 (index wrap `65534 -> 0` and max wrapped `slotsUntilPhase`).
            SuccessOrQuit(maxPeriod.Init(kStartTime, kMaxPeriod, 0, 1, 2));

            maxPeriod.FindNextListenWindow(kStartTime - 1, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime);
            VerifyOrQuit(window.GetDuration() == 3 * kSlotDur);

            maxPeriod.FindNextListenWindow(kStartTime + 1, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime + kMaxPeriod * kSlotDur);

            maxPeriod.FindNextListenWindow(kStartTime + (kMaxPeriod - 1) * kSlotDur + 1, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime + kMaxPeriod * kSlotDur);

            // Max period with phase `kMaxPeriod - 1` (max forward `slotsUntilPhase` and wrap from last slot).
            SuccessOrQuit(maxPeriod.Init(kStartTime, kMaxPeriod, kMaxPeriod - 1, 1, 2));

            maxPeriod.FindNextListenWindow(kStartTime, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime + (kMaxPeriod - 1) * kSlotDur);

            maxPeriod.FindNextListenWindow(kStartTime + (kMaxPeriod - 1) * kSlotDur + 1, window);
            VerifyOrQuit(window.GetStartTime() == kStartTime + (2ULL * kMaxPeriod - 1) * kSlotDur);
        }

        // 9. Step through 5 consecutive listen windows.
        {
            Radio::Time64 queryTime     = kStartTime - 2 * kPeriod * kSlotDur;
            Radio::Time64 expectedStart = kStartTime - (2 * kPeriod - kPhase) * kSlotDur;

            for (uint8_t iter = 0; iter < 5; iter++)
            {
                bounded.FindNextListenWindow(queryTime, window);
                VerifyOrQuit(window.GetStartTime() == expectedStart);
                VerifyOrQuit(window.GetDuration() == 6 * kSlotDur);
                queryTime = window.GetStartTime() + 1;
                expectedStart += kPeriod * kSlotDur;
            }
        }
    }

    printf("TestListenScheduleFindNextListenWindow() passed\n");
}

void TestListenScheduleRebaseStartTime(void)
{
    static const uint16_t kPeriods[]     = {1, 5, 16, 100, NumericLimits<uint16_t>::kMax};
    static const uint64_t kSlotDur       = SlotGrid::kSlotDuration;
    static const uint64_t kStrideDur     = SlotGrid::kStrideDuration;
    static const uint64_t kBaseStartTime = 50000123ULL;

    // Rebase on unspecified schedule is a no-op.
    {
        ListenSchedule schedule;

        schedule.RebaseStartTime(kBaseStartTime);
        VerifyOrQuit(!schedule.IsSpecified());
        VerifyOrQuit(schedule.GetStartTime() == 0);
        schedule.RebaseStartTime(0);
        VerifyOrQuit(!schedule.IsSpecified());
        VerifyOrQuit(schedule.GetStartTime() == 0);
    }

    for (uint16_t period : kPeriods)
    {
        const uint16_t phases[] = {
            0,
            static_cast<uint16_t>(1 % period),
            static_cast<uint16_t>(period / 2),
            static_cast<uint16_t>(period - 1),
        };
        const uint64_t queryTimes[] = {
            0,
            kBaseStartTime,
            kBaseStartTime + 1,
            kBaseStartTime + kSlotDur - 1,
            kBaseStartTime + kSlotDur,
            kBaseStartTime + kStrideDur - 1,
            kBaseStartTime + kStrideDur,
            kBaseStartTime + 3 * kStrideDur + 200,
            kBaseStartTime + (period + 5) * kSlotDur,
            kBaseStartTime + (2 * period + 7) * kSlotDur + kSlotDur / 2,
            kBaseStartTime - 1,
            kBaseStartTime - kSlotDur,
            kBaseStartTime - kStrideDur + 1,
            kBaseStartTime - kStrideDur,
            kBaseStartTime - 3 * kStrideDur - 100,
            kBaseStartTime - (period + 3) * kSlotDur + 100,
        };

        for (uint16_t phase : phases)
        {
            ListenSchedule orig;

            SuccessOrQuit(orig.Init(kBaseStartTime, period, phase, 4, 6));

            for (Radio::Time64 queryTime : queryTimes)
            {
                ListenSchedule rebased = orig;

                rebased.RebaseStartTime(queryTime);

                VerifyOrQuit(rebased.IsSpecified());
                VerifyOrQuit(rebased.GetStartTime() >= queryTime);
                VerifyOrQuit((rebased.GetStartTime() - queryTime) < kStrideDur);
                VerifyOrQuit(rebased.IsStrideAlignedWith(orig));
                VerifyOrQuit(rebased.GetPeriod() == orig.GetPeriod());
                VerifyOrQuit(rebased.GetPhase() < rebased.GetPeriod());
                VerifyOrQuit(rebased.GetMinDuration() == orig.GetMinDuration());
                VerifyOrQuit(rebased.GetExtendedDuration() == orig.GetExtendedDuration());

                for (Radio::Time64 checkTime : queryTimes)
                {
                    TimeWindow origWin;
                    TimeWindow rebasedWin;

                    orig.FindNextListenWindow(checkTime, origWin);
                    rebased.FindNextListenWindow(checkTime, rebasedWin);

                    VerifyOrQuit(rebasedWin.GetStartTime() == origWin.GetStartTime());
                    VerifyOrQuit(rebasedWin.GetDuration() == origWin.GetDuration());
                }
            }
        }
    }

    printf("TestListenScheduleRebaseStartTime() passed\n");
}

void TestListenScheduleRebaseTo(void)
{
    static const uint16_t kPeriods[]     = {1, 5, 16, 100, NumericLimits<uint16_t>::kMax};
    static const uint64_t kSlotDur       = SlotGrid::kSlotDuration;
    static const uint64_t kStrideDur     = SlotGrid::kStrideDuration;
    static const uint64_t kBaseStartTime = 200000123ULL;
    static const uint8_t  kBitmap[]      = {0xff};

    // Unspecified SLW with specified or unspecified RAM is a no-op.
    {
        ListenSchedule    schedule;
        RadioAvailability ram;

        SuccessOrQuit(schedule.RebaseTo(ram));
        VerifyOrQuit(!schedule.IsSpecified());
        VerifyOrQuit(schedule.GetStartTime() == 0);

        SuccessOrQuit(ram.Init(kBaseStartTime + 17, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
        SuccessOrQuit(schedule.RebaseTo(ram));
        VerifyOrQuit(!schedule.IsSpecified());
        VerifyOrQuit(schedule.GetStartTime() == 0);
    }

    // Specified SLW with unspecified RAM is a no-op.
    {
        ListenSchedule    schedule;
        RadioAvailability ram;

        SuccessOrQuit(schedule.Init(kBaseStartTime, 16, 5, 2, 3));
        SuccessOrQuit(schedule.RebaseTo(ram));
        VerifyOrQuit(schedule.IsSpecified());
        VerifyOrQuit(schedule.GetStartTime() == kBaseStartTime);
        VerifyOrQuit(schedule.GetPeriod() == 16);
        VerifyOrQuit(schedule.GetPhase() == 5);
        VerifyOrQuit(schedule.GetMinDuration() == 2);
        VerifyOrQuit(schedule.GetExtendedDuration() == 3);
    }

    // Unaligned RAM start times return `kErrorInvalidArgs` and leave SLW unchanged.
    {
        static const Radio::Time64 kUnalignedTimes[] = {
            kBaseStartTime + 1,
            kBaseStartTime - 1,
            kBaseStartTime + kSlotDur / 2,
            kBaseStartTime - kSlotDur / 2,
            kBaseStartTime + kSlotDur - 1,
            kBaseStartTime - kSlotDur + 1,
            kBaseStartTime + 3 * kSlotDur + 17,
            kBaseStartTime - 3 * kSlotDur - 17,
        };

        ListenSchedule schedule;

        SuccessOrQuit(schedule.Init(kBaseStartTime, 16, 5, 2, 3));

        for (Radio::Time64 ramStart : kUnalignedTimes)
        {
            RadioAvailability ram;

            SuccessOrQuit(ram.Init(ramStart, RadioAvailability::kSlotDuration625Usec, 8, kBitmap));
            VerifyOrQuit(schedule.RebaseTo(ram) == kErrorInvalidArgs);
            VerifyOrQuit(schedule.GetStartTime() == kBaseStartTime);
            VerifyOrQuit(schedule.GetPeriod() == 16);
            VerifyOrQuit(schedule.GetPhase() == 5);
            VerifyOrQuit(schedule.GetMinDuration() == 2);
            VerifyOrQuit(schedule.GetExtendedDuration() == 3);
        }
    }

    // Aligned RAM start times rebase SLW to match RAM start time exactly while preserving all listen windows.
    for (uint16_t period : kPeriods)
    {
        const uint16_t phases[] = {
            0,
            static_cast<uint16_t>(1 % period),
            static_cast<uint16_t>(period / 2),
            static_cast<uint16_t>(period - 1),
        };
        const Radio::Time64 alignedTimes[] = {
            kBaseStartTime,
            kBaseStartTime + kSlotDur,
            kBaseStartTime + 3 * kSlotDur,
            kBaseStartTime + kStrideDur,
            kBaseStartTime + (period + 5) * kSlotDur,
            kBaseStartTime + (2 * period + 7) * kSlotDur,
            kBaseStartTime - kSlotDur,
            kBaseStartTime - 3 * kSlotDur,
            kBaseStartTime - kStrideDur,
            kBaseStartTime - (period + 3) * kSlotDur,
            kBaseStartTime - (2 * period + 5) * kSlotDur,
        };
        const Radio::Time64 checkTimes[] = {
            0,
            kBaseStartTime - 2 * kStrideDur,
            kBaseStartTime - kSlotDur - 1,
            kBaseStartTime - 1,
            kBaseStartTime,
            kBaseStartTime + 1,
            kBaseStartTime + kSlotDur,
            kBaseStartTime + 3 * kStrideDur + 200,
            kBaseStartTime + (period + 5) * kSlotDur + 100,
        };

        for (uint16_t phase : phases)
        {
            ListenSchedule orig;

            SuccessOrQuit(orig.Init(kBaseStartTime, period, phase, 4, 6));

            for (Radio::Time64 ramStart : alignedTimes)
            {
                RadioAvailability ram;
                ListenSchedule    rebased = orig;

                SuccessOrQuit(ram.Init(ramStart, RadioAvailability::kSlotDuration1250Usec, 8, kBitmap));
                SuccessOrQuit(rebased.RebaseTo(ram));

                VerifyOrQuit(rebased.IsSpecified());
                VerifyOrQuit(rebased.GetStartTime() == ram.GetStartTime());
                VerifyOrQuit(rebased.GetPeriod() == orig.GetPeriod());
                VerifyOrQuit(rebased.GetPhase() < rebased.GetPeriod());
                VerifyOrQuit(rebased.GetMinDuration() == orig.GetMinDuration());
                VerifyOrQuit(rebased.GetExtendedDuration() == orig.GetExtendedDuration());

                for (Radio::Time64 checkTime : checkTimes)
                {
                    TimeWindow origWin;
                    TimeWindow rebasedWin;

                    orig.FindNextListenWindow(checkTime, origWin);
                    rebased.FindNextListenWindow(checkTime, rebasedWin);

                    VerifyOrQuit(rebasedWin.GetStartTime() == origWin.GetStartTime());
                    VerifyOrQuit(rebasedWin.GetDuration() == origWin.GetDuration());
                }
            }
        }
    }

    printf("TestListenScheduleRebaseTo() passed\n");
}

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE

//----------------------------------------------------------------------------------------------------------------------

#if OT_CONFIG_THREAD_DIRECT_ENABLE

static uint64_t     sRadioTimeOffset    = 0;
static uint64_t     sNow                = 0;
static uint32_t     sMicroAlarmTime     = 0;
static bool         sMicroTimerStarted  = false;
static uint32_t     sMilliAlarmTime     = 0;
static bool         sMilliTimerStarted  = false;
static otRadioState sRadioState         = OT_RADIO_STATE_DISABLED;
static uint8_t      sChannel            = 0;
static uint32_t     sReceiveChangeCount = 0;
static uint32_t     sSleepChangeCount   = 0;

extern "C" {

uint64_t otPlatRadioGetNow(otInstance *aInstance)
{
    OT_UNUSED_VARIABLE(aInstance);

    return sNow + sRadioTimeOffset;
}

otError otPlatRadioReceive(otInstance *aInstance, uint8_t aChannel)
{
    OT_UNUSED_VARIABLE(aInstance);

    if ((sRadioState != OT_RADIO_STATE_RECEIVE) || (sChannel != aChannel))
    {
        sReceiveChangeCount++;
    }

    sRadioState = OT_RADIO_STATE_RECEIVE;
    sChannel    = aChannel;

    return OT_ERROR_NONE;
}

otError otPlatRadioSleep(otInstance *aInstance)
{
    OT_UNUSED_VARIABLE(aInstance);

    if (sRadioState != OT_RADIO_STATE_SLEEP)
    {
        sSleepChangeCount++;
    }

    sRadioState = OT_RADIO_STATE_SLEEP;

    return OT_ERROR_NONE;
}

otRadioCaps otPlatRadioGetCaps(otInstance *aInstance)
{
    OT_UNUSED_VARIABLE(aInstance);

    return OT_RADIO_CAPS_SCHEDULED_TX;
}

uint8_t otPlatRadioGetCslAccuracy(otInstance *aInstance)
{
    OT_UNUSED_VARIABLE(aInstance);

    return 0;
}

uint8_t otPlatRadioGetCslUncertainty(otInstance *aInstance)
{
    OT_UNUSED_VARIABLE(aInstance);

    return 0;
}

void otPlatAlarmMicroStartAt(otInstance *aInstance, uint32_t aT0, uint32_t aDt)
{
    OT_UNUSED_VARIABLE(aInstance);

    sMicroTimerStarted = true;
    sMicroAlarmTime    = aT0 + aDt;
}

void otPlatAlarmMicroStop(otInstance *aInstance)
{
    OT_UNUSED_VARIABLE(aInstance);

    sMicroTimerStarted = false;
}

uint32_t otPlatAlarmMicroGetNow(void) { return static_cast<uint32_t>(sNow); }

void otPlatAlarmMilliStartAt(otInstance *aInstance, uint32_t aT0, uint32_t aDt)
{
    OT_UNUSED_VARIABLE(aInstance);

    sMilliTimerStarted = true;
    sMilliAlarmTime    = aT0 + aDt;
}

void otPlatAlarmMilliStop(otInstance *aInstance)
{
    OT_UNUSED_VARIABLE(aInstance);

    sMilliTimerStarted = false;
}

uint32_t otPlatAlarmMilliGetNow(void) { return static_cast<uint32_t>(sNow / 1000); }

} // extern "C"

static void ResetPlatformState(uint64_t aRadioTimeOffset = 0)
{
    sRadioTimeOffset    = aRadioTimeOffset;
    sNow                = 0;
    sMicroAlarmTime     = 0;
    sMicroTimerStarted  = false;
    sMilliAlarmTime     = 0;
    sMilliTimerStarted  = false;
    sRadioState         = OT_RADIO_STATE_DISABLED;
    sChannel            = 0;
    sReceiveChangeCount = 0;
    sSleepChangeCount   = 0;
}

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE

#if OPENTHREAD_CONFIG_TD_WAKE_LISTENER_ENABLE

static constexpr uint64_t kRadioTimeOffsets[] = {0, 1000, 1000000};

static void AdvanceTime(Instance &aInstance, uint32_t aDurationUs)
{
    uint64_t endTime = sNow + aDurationUs;

    while (sNow < endTime)
    {
        sNow++;

        while (sMicroTimerStarted && (static_cast<int32_t>(static_cast<uint32_t>(sNow) - sMicroAlarmTime) >= 0))
        {
            sMicroTimerStarted = false;
            otPlatAlarmMicroFired(&aInstance);
        }

        if ((sNow % 1000) == 0)
        {
            while (sMilliTimerStarted &&
                   (static_cast<int32_t>(static_cast<uint32_t>(sNow / 1000) - sMilliAlarmTime) >= 0))
            {
                sMilliTimerStarted = false;
                otPlatAlarmMilliFired(&aInstance);
            }
        }

        while (otTaskletsArePending(&aInstance))
        {
            otTaskletsProcess(&aInstance);
        }
    }
}

static void AdvanceTo(Instance &aInstance, uint64_t aTargetTimeUs)
{
    VerifyOrQuit(aTargetTimeUs >= sNow);
    AdvanceTime(aInstance, static_cast<uint32_t>(aTargetTimeUs - sNow));
}

void TestListenerConfigAndApi(void)
{
    Instance          *instance;
    Listener          *listener;
    Listener::Config   config;
    Listener::Config   invalidConfig;
    Listener::WakeInfo wakeInfo;
    Radio::Time64      now;
    Radio::Time64      farNow;

    ResetPlatformState(10000000ULL);

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    listener = &instance->Get<Listener>();
    now      = instance->Get<Radio::Radio>().GetNow();

    // Verify `Config` defaults when cleared (`mChannel == 0`, `mInterval == 0`, `mDuration == 0`, `mStartTime == 0`).
    config.Clear();
    VerifyOrQuit(config.GetChannel() == Listener::Config::kDefaultChannel);
    VerifyOrQuit(config.GetInterval() == Listener::Config::kDefaultInterval);
    VerifyOrQuit(config.GetDuration() == Listener::Config::kDefaultDuration);
    VerifyOrQuit(config.DetermineStartTime(now) == now);
    VerifyOrQuit(config.IsValid(now));

    // Verify `Config` getters with explicit values.
    config.mChannel  = 15;
    config.mInterval = 50000;
    config.mDuration = 4000;
    VerifyOrQuit(config.GetChannel() == 15);
    VerifyOrQuit(config.GetInterval() == 50000);
    VerifyOrQuit(config.GetDuration() == 4000);
    VerifyOrQuit(config.IsValid(now));

    // Verify valid channel boundaries (11 and 26).
    config.mChannel = 11;
    VerifyOrQuit(config.IsValid(now));
    config.mChannel = 26;
    VerifyOrQuit(config.IsValid(now));

    // Verify invalid channels (below 11 or above 26).
    invalidConfig          = config;
    invalidConfig.mChannel = 10;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(listener->Start(invalidConfig) == kErrorInvalidArgs);

    invalidConfig.mChannel = 27;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(listener->Start(invalidConfig) == kErrorInvalidArgs);

    // Verify interval vs duration validation (`GetInterval() >= GetDuration()`).
    config.Clear();
    config.mChannel  = 15;
    config.mDuration = 8000;
    config.mInterval = 8000;
    VerifyOrQuit(config.IsValid(now));

    invalidConfig           = config;
    invalidConfig.mInterval = 7999;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(listener->Start(invalidConfig) == kErrorInvalidArgs);

    // Explicit interval smaller than default duration (`kDefaultDuration` is 8000).
    invalidConfig.Clear();
    invalidConfig.mInterval = Listener::Config::kDefaultDuration - 1;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(listener->Start(invalidConfig) == kErrorInvalidArgs);

    // Explicit duration larger than default interval (`kDefaultInterval` is 1000000).
    invalidConfig.Clear();
    invalidConfig.mDuration = Listener::Config::kDefaultInterval + 1;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(listener->Start(invalidConfig) == kErrorInvalidArgs);

    // Verify `kMaxInterval` boundary on interval.
    config.Clear();
    config.mInterval = Listener::Config::kMaxInterval;
    VerifyOrQuit(config.IsValid(now));

    invalidConfig.Clear();
    invalidConfig.mInterval = Listener::Config::kMaxInterval + 1;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(listener->Start(invalidConfig) == kErrorInvalidArgs);

    // Verify `mStartTime` validation and `DetermineStartTime()` phase alignment for past, current, and future values.
    config.Clear();
    config.mInterval  = 50000;
    config.mStartTime = now;
    VerifyOrQuit(config.IsValid(now));
    VerifyOrQuit(config.DetermineStartTime(now) == now);

    // Exact multiple in the past aligns directly to `now`.
    config.mStartTime = now - 100ULL * 50000;
    VerifyOrQuit(config.IsValid(now));
    VerifyOrQuit(config.DetermineStartTime(now) == now);

    // Arbitrary far-past anchor (millions of intervals ago) is valid and aligns to the next grid point `>= farNow`.
    farNow            = 5000000000000ULL;
    config.mStartTime = farNow - (1000000ULL * 50000 + 12345);
    VerifyOrQuit(config.IsValid(farNow));
    VerifyOrQuit(config.DetermineStartTime(farNow) == farNow + (50000 - 12345));

    // Future `mStartTime` up to `now + kMaxFutureStartOffset` is valid and preserved as-is.
    config.mStartTime = now + 1;
    VerifyOrQuit(config.IsValid(now));
    VerifyOrQuit(config.DetermineStartTime(now) == now + 1);

    config.mStartTime = now + Listener::Config::kMaxFutureStartOffset;
    VerifyOrQuit(config.IsValid(now));
    VerifyOrQuit(config.DetermineStartTime(now) == now + Listener::Config::kMaxFutureStartOffset);

    // Future `mStartTime` exceeding `now + kMaxFutureStartOffset` is rejected.
    invalidConfig.Clear();
    invalidConfig.mStartTime = now + Listener::Config::kMaxFutureStartOffset + 1;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(listener->Start(invalidConfig) == kErrorInvalidArgs);

    invalidConfig.mStartTime = Radio::kMaxTime64;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(listener->Start(invalidConfig) == kErrorInvalidArgs);

    // Verify initial stopped state and public C API behavior.
    VerifyOrQuit(!listener->IsRunning());
    VerifyOrQuit(!otThreadDirectListenerIsRunning(instance));
    VerifyOrQuit(listener->GetWakeInfo(wakeInfo) == kErrorInvalidState);
    VerifyOrQuit(otThreadDirectListenerGetWakeInfo(instance, &wakeInfo) == OT_ERROR_INVALID_STATE);

    // Calling `Stop()` when already stopped is a safe no-op.
    otThreadDirectListenerStop(instance);
    VerifyOrQuit(!otThreadDirectListenerIsRunning(instance));

    // Start listener with valid configuration.
    config.Clear();
    config.mChannel  = 18;
    config.mInterval = 20000;
    config.mDuration = 2000;
    SuccessOrQuit(otThreadDirectListenerStart(instance, &config));
    VerifyOrQuit(listener->IsRunning());
    VerifyOrQuit(otThreadDirectListenerIsRunning(instance));

    // Starting again while already running must return `OT_ERROR_BUSY`.
    VerifyOrQuit(otThreadDirectListenerStart(instance, &config) == OT_ERROR_BUSY);
    VerifyOrQuit(otThreadDirectListenerStart(instance, &invalidConfig) == OT_ERROR_BUSY);

    // Querying `GetWakeInfo()` while running with no wake received returns `OT_ERROR_NOT_FOUND`.
    VerifyOrQuit(otThreadDirectListenerGetWakeInfo(instance, &wakeInfo) == OT_ERROR_NOT_FOUND);

    // Stop listener and verify state transitions back to stopped.
    otThreadDirectListenerStop(instance);
    VerifyOrQuit(!otThreadDirectListenerIsRunning(instance));
    VerifyOrQuit(otThreadDirectListenerGetWakeInfo(instance, &wakeInfo) == OT_ERROR_INVALID_STATE);

    // Restart with all-zero default config.
    config.Clear();
    SuccessOrQuit(otThreadDirectListenerStart(instance, &config));
    VerifyOrQuit(otThreadDirectListenerIsRunning(instance));

    otThreadDirectListenerStop(instance);
    VerifyOrQuit(!otThreadDirectListenerIsRunning(instance));

    testFreeInstance(instance);

    printf("TestListenerConfigAndApi() passed\n");
}

void TestListenerPeriodicWindows(void)
{
    static constexpr uint8_t  kChannel      = 17;
    static constexpr uint32_t kDuration     = 1500;
    static constexpr uint32_t kInterval     = 6000;
    static constexpr uint32_t kPeriods      = 4;
    static constexpr uint32_t kTimedRxAhead = OPENTHREAD_CONFIG_MAC_TIMED_RX_TIME_AHEAD;

    for (uint64_t timeOffset : kRadioTimeOffsets)
    {
        Instance        *instance;
        Mac::SubMac     *subMac;
        Listener        *listener;
        Listener::Config config;

        ResetPlatformState(timeOffset);

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        subMac   = &instance->Get<Mac::SubMac>();
        listener = &instance->Get<Listener>();

        SuccessOrQuit(subMac->Enable());
        SuccessOrQuit(subMac->Sleep());
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        sReceiveChangeCount = 0;
        sSleepChangeCount   = 0;

        AdvanceTime(*instance, 1234);

        // 1. Start listener and verify periodic receive and sleep windows across multiple intervals.
        config.Clear();
        config.mChannel  = kChannel;
        config.mDuration = kDuration;
        config.mInterval = kInterval;

        SuccessOrQuit(listener->Start(config));

        // First receive window starts immediately at `now`.
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kChannel);
        VerifyOrQuit(sReceiveChangeCount == 1);
        VerifyOrQuit(sSleepChangeCount == 0);

        for (uint32_t period = 0; period < kPeriods; period++)
        {
            uint32_t activeDuration = (period == 0) ? kDuration : (kDuration + kTimedRxAhead);

            // Stay in receive for `activeDuration - 1` microseconds.
            AdvanceTime(*instance, activeDuration - 1);
            VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
            VerifyOrQuit(sChannel == kChannel);
            VerifyOrQuit(sReceiveChangeCount == period + 1);
            VerifyOrQuit(sSleepChangeCount == period);

            // At window end, the radio transitions to sleep.
            AdvanceTime(*instance, 1);
            VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
            VerifyOrQuit(sReceiveChangeCount == period + 1);
            VerifyOrQuit(sSleepChangeCount == period + 1);

            // Stay in sleep until `kTimedRxAhead` before the next periodic window.
            AdvanceTime(*instance, (kInterval - kDuration - kTimedRxAhead) - 1);
            VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
            VerifyOrQuit(sReceiveChangeCount == period + 1);
            VerifyOrQuit(sSleepChangeCount == period + 1);

            // Next periodic window starts `kTimedRxAhead` ahead of `kInterval` on `kChannel`.
            AdvanceTime(*instance, 1);
            VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
            VerifyOrQuit(sChannel == kChannel);
            VerifyOrQuit(sReceiveChangeCount == period + 2);
            VerifyOrQuit(sSleepChangeCount == period + 1);
        }

        // 2. Stop listener while in the middle of an active receive window.
        AdvanceTime(*instance, 500);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);

        listener->Stop();
        VerifyOrQuit(!listener->IsRunning());

        // The already-active timed receive window finishes its remaining duration
        // (`kDuration + kTimedRxAhead - 500`) and then sleeps, with no further periodic windows scheduled afterward.
        AdvanceTime(*instance, (kDuration + kTimedRxAhead - 500) - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(sReceiveChangeCount == kPeriods + 1);
        VerifyOrQuit(sSleepChangeCount == kPeriods + 1);

        AdvanceTime(*instance, kInterval * 3);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(sReceiveChangeCount == kPeriods + 1);
        VerifyOrQuit(sSleepChangeCount == kPeriods + 1);

        // 3. Restart with a different configuration and stop during the sleep phase between windows.
        sReceiveChangeCount = 0;
        sSleepChangeCount   = 0;

        config.Clear();
        config.mChannel  = 22;
        config.mDuration = 1000;
        config.mInterval = 5000;

        SuccessOrQuit(listener->Start(config));
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == 22);
        VerifyOrQuit(sReceiveChangeCount == 1);

        AdvanceTime(*instance, 1000);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(sSleepChangeCount == 1);

        // Advance partway through the sleep phase and stop the listener.
        AdvanceTime(*instance, 1500);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        listener->Stop();
        VerifyOrQuit(!listener->IsRunning());

        // Verify no further windows start across multiple intervals.
        AdvanceTime(*instance, 15000);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(sReceiveChangeCount == 1);
        VerifyOrQuit(sSleepChangeCount == 1);

        // 4. Start with default configuration (`mChannel = 0`, `mDuration = 0`, `mInterval = 0`).
        sReceiveChangeCount = 0;
        sSleepChangeCount   = 0;

        config.Clear();
        SuccessOrQuit(listener->Start(config));
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == Listener::Config::kDefaultChannel);
        VerifyOrQuit(sReceiveChangeCount == 1);

        AdvanceTime(*instance, Listener::Config::kDefaultDuration - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == Listener::Config::kDefaultChannel);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(sSleepChangeCount == 1);

        AdvanceTime(*instance,
                    (Listener::Config::kDefaultInterval - Listener::Config::kDefaultDuration - kTimedRxAhead) - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(sReceiveChangeCount == 1);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == Listener::Config::kDefaultChannel);
        VerifyOrQuit(sReceiveChangeCount == 2);

        listener->Stop();

        // 5. Start with `mDuration == mInterval` (100% duty cycle) and verify back-to-back receive windows.
        AdvanceTime(*instance, Listener::Config::kDefaultDuration + kTimedRxAhead);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        config.Clear();
        config.mChannel  = 19;
        config.mDuration = 4000;
        config.mInterval = 4000;
        SuccessOrQuit(listener->Start(config));
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == 19);

        for (uint32_t period = 0; period < kPeriods; period++)
        {
            AdvanceTime(*instance, 4000 - 1);
            VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
            VerifyOrQuit(sChannel == 19);

            AdvanceTime(*instance, 1);
            VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
            VerifyOrQuit(sChannel == 19);
        }

        listener->Stop();
        AdvanceTime(*instance, 4000);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        // 6. Toggle `subMac->Disable()` and `subMac->Enable()` across multiple elapsed intervals while listener runs.
        config.Clear();
        config.mChannel  = 21;
        config.mDuration = 1000;
        config.mInterval = 5000;
        SuccessOrQuit(listener->Start(config));
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == 21);

        // Finish first window `[T0, T0 + 1000)` and advance 1000 us into sleep (`T0 + 2000`).
        AdvanceTime(*instance, 2000);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        // Disable `SubMac` and advance 11000 us (`T0 + 13000`), skipping windows at `T0 + 5000` and `T0 + 10000`.
        SuccessOrQuit(subMac->Disable());
        sReceiveChangeCount = 0;

        AdvanceTime(*instance, 11000);
        VerifyOrQuit(sReceiveChangeCount == 0);

        // Re-enable `SubMac` at `T0 + 13000`; next window `[T0 + 15000 - kTimedRxAhead, T0 + 16000)` is
        // `2000 - kTimedRxAhead` us away.
        SuccessOrQuit(subMac->Enable());
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(sReceiveChangeCount == 0);

        AdvanceTime(*instance, (2000 - kTimedRxAhead) - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == 21);
        VerifyOrQuit(sReceiveChangeCount == 1);

        AdvanceTime(*instance, (1000 + kTimedRxAhead) - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        listener->Stop();

        // 7. Start with explicit `mStartTime` in the future and then far in the past.
        sReceiveChangeCount = 0;
        sSleepChangeCount   = 0;

        config.Clear();
        config.mChannel   = 23;
        config.mDuration  = 1000;
        config.mInterval  = 5000;
        config.mStartTime = instance->Get<Radio::Radio>().GetNow() + 3500;

        SuccessOrQuit(listener->Start(config));
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(sReceiveChangeCount == 0);

        AdvanceTime(*instance, (3500 - kTimedRxAhead) - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(sReceiveChangeCount == 0);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == 23);
        VerifyOrQuit(sReceiveChangeCount == 1);

        AdvanceTime(*instance, (1000 + kTimedRxAhead) - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        AdvanceTime(*instance, (4000 - kTimedRxAhead) - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == 23);
        VerifyOrQuit(sReceiveChangeCount == 2);

        listener->Stop();
        AdvanceTime(*instance, 1000 + kTimedRxAhead);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        // Past `mStartTime` (10 intervals + 1800 us ago) aligns to the next grid point (3200 us ahead).
        sReceiveChangeCount = 0;
        sSleepChangeCount   = 0;

        config.Clear();
        config.mChannel   = 24;
        config.mDuration  = 1000;
        config.mInterval  = 5000;
        config.mStartTime = instance->Get<Radio::Radio>().GetNow() - (10 * 5000 + 1800);

        SuccessOrQuit(listener->Start(config));
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(sReceiveChangeCount == 0);

        AdvanceTime(*instance, (3200 - kTimedRxAhead) - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);
        VerifyOrQuit(sReceiveChangeCount == 0);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == 24);
        VerifyOrQuit(sReceiveChangeCount == 1);

        AdvanceTime(*instance, 1000 + kTimedRxAhead);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        AdvanceTime(*instance, (4000 - kTimedRxAhead) - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == 24);
        VerifyOrQuit(sReceiveChangeCount == 2);

        listener->Stop();

        testFreeInstance(instance);
    }

    // 8. Start at `startTime < kTimedRxAhead` (`now == 0`, `timeOffset == 0`): first window is clamped at `0` without
    // underflow, while subsequent periodic windows still receive the full `kTimedRxAhead`.
    {
        Instance        *instance;
        Mac::SubMac     *subMac;
        Listener        *listener;
        Listener::Config config;

        ResetPlatformState(0);

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        subMac   = &instance->Get<Mac::SubMac>();
        listener = &instance->Get<Listener>();

        SuccessOrQuit(subMac->Enable());
        SuccessOrQuit(subMac->Sleep());
        VerifyOrQuit(instance->Get<Radio::Radio>().GetNow() == 0);

        config.Clear();
        config.mChannel  = 25;
        config.mDuration = 1000;
        config.mInterval = 5000;

        SuccessOrQuit(listener->Start(config));
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == 25);

        // First window `[0, 1000)` ends at `1000`.
        AdvanceTime(*instance, 1000 - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        // Second window `[5000 - kTimedRxAhead, 6000)` gets full `kTimedRxAhead`.
        AdvanceTime(*instance, (4000 - kTimedRxAhead) - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == 25);

        AdvanceTime(*instance, (1000 + kTimedRxAhead) - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);

        AdvanceTime(*instance, 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        listener->Stop();

        // 9. When `0 < mInterval - mDuration < kTimedRxAhead`, the first window still opens full `kTimedRxAhead`
        // before `mStartTime`, and subsequent overlapping windows run seamlessly back-to-back without sleeping.
        if (kTimedRxAhead > 1)
        {
            uint32_t slack = kTimedRxAhead / 2;

            AdvanceTime(*instance, 5000);
            sReceiveChangeCount = 0;
            sSleepChangeCount   = 0;

            config.Clear();
            config.mChannel   = 26;
            config.mDuration  = 1000;
            config.mInterval  = 1000 + slack;
            config.mStartTime = instance->Get<Radio::Radio>().GetNow() + 2000;

            SuccessOrQuit(listener->Start(config));
            VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

            // First window starts full `kTimedRxAhead` ahead of `mStartTime` (`2000 - kTimedRxAhead` from now).
            AdvanceTime(*instance, (2000 - kTimedRxAhead) - 1);
            VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

            AdvanceTime(*instance, 1);
            VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
            VerifyOrQuit(sChannel == 26);

            // Advance through the first window (`1000 + kTimedRxAhead`) and subsequent overlapping periods.
            AdvanceTime(*instance, 1000 + kTimedRxAhead);
            VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
            VerifyOrQuit(sChannel == 26);

            for (uint32_t period = 0; period < kPeriods; period++)
            {
                AdvanceTime(*instance, (1000 + slack) - 1);
                VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
                VerifyOrQuit(sChannel == 26);

                AdvanceTime(*instance, 1);
                VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
                VerifyOrQuit(sChannel == 26);
            }

            VerifyOrQuit(sReceiveChangeCount == 1);
            VerifyOrQuit(sSleepChangeCount == 0);

            listener->Stop();
        }

        testFreeInstance(instance);
    }

    printf("TestListenerPeriodicWindows() passed\n");
}

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE

void TestListenerAndCslScheduling(void)
{
    static constexpr uint8_t  kCslChannel          = 15;
    static constexpr uint8_t  kTdChannel           = 20;
    static constexpr uint16_t kCslPeriodTenSymbols = 250;
    static constexpr uint32_t kCslPeriodUs         = Mac::CslPeriodToUsec(kCslPeriodTenSymbols); // 40000 us
    static constexpr uint32_t kTimedRxAhead        = OPENTHREAD_CONFIG_MAC_TIMED_RX_TIME_AHEAD;
    static constexpr uint32_t kCslAhead            = kTimedRxAhead + Radio::kHeaderPhrDuration;
    static constexpr uint32_t kCslAfter            = OPENTHREAD_CONFIG_MIN_RECEIVE_ON_AFTER;
    static constexpr uint32_t kCslDuration         = kCslAhead + kCslAfter;
    static constexpr uint64_t kCslSyncTime         = 10000;

    for (uint64_t timeOffset : kRadioTimeOffsets)
    {
        Instance            *instance;
        Mac::SubMac         *subMac;
        Listener            *listener;
        Radio::ClockAccuracy cslAccuracy;
        Mac::ExtAddress      extAddr;
        Listener::Config     config;
        uint64_t             cslStart;
        uint64_t             cslEnd;
        uint64_t             tdStart;
        uint64_t             tdEnd;
        uint32_t             rxCountBefore;

        ResetPlatformState(timeOffset);

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        subMac   = &instance->Get<Mac::SubMac>();
        listener = &instance->Get<Listener>();

        SuccessOrQuit(subMac->Enable());
        SuccessOrQuit(subMac->Sleep());

        // Set parent clock accuracy and uncertainty to 0 so each CSL window around sample time
        // `T_k = kCslSyncTime + k * kCslPeriodUs` is `[T_k - kCslAhead, T_k + kCslAfter)`.
        cslAccuracy.SetAccuracy(0);
        cslAccuracy.SetUncertainty(0);
        subMac->SetCslParentAccuracy(cslAccuracy);
        extAddr.Clear();

        AdvanceTo(*instance, kCslSyncTime);
        subMac->SetCslParams(kCslPeriodTenSymbols, kCslChannel, Mac::kShortAddrBroadcast, extAddr);

        // CSL Window 0 (`[kCslSyncTime - kCslAhead, kCslSyncTime + kCslAfter)`) is immediately active.
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);

        AdvanceTo(*instance, kCslSyncTime + kCslAfter - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);

        AdvanceTo(*instance, kCslSyncTime + kCslAfter);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        //--------------------------------------------------------------------------------------------------------------
        // Scenario 1: Non-overlapping TD and CSL windows (TD window before CSL Window 1, and TD window after it).
        // CSL Window 1 is `[cslStart, cslEnd)` around `kCslSyncTime + 1 * kCslPeriodUs` (50000 us).

        cslStart = kCslSyncTime + 1 * kCslPeriodUs - kCslAhead;
        cslEnd   = cslStart + kCslDuration;

        tdStart = 20000;
        tdEnd   = tdStart + 4000;

        AdvanceTo(*instance, tdStart);

        config.Clear();
        config.mChannel  = kTdChannel;
        config.mDuration = 4000;
        config.mInterval = 40000;
        SuccessOrQuit(listener->Start(config));

        // TD window `[20000, 24000)` is active on `kTdChannel`.
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, tdEnd - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, tdEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        // CSL Window 1 `[cslStart, cslEnd)` runs on `kCslChannel`.
        AdvanceTo(*instance, cslStart - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        AdvanceTo(*instance, cslStart);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);

        AdvanceTo(*instance, cslEnd - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);

        AdvanceTo(*instance, cslEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        // Second TD window `[60000 - kTimedRxAhead, 64000)` runs after CSL Window 1 on `kTdChannel`.
        tdStart = 60000 - kTimedRxAhead;
        tdEnd   = 60000 + 4000;

        AdvanceTo(*instance, tdStart - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        AdvanceTo(*instance, tdStart);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, tdEnd - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, tdEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        listener->Stop();

        //--------------------------------------------------------------------------------------------------------------
        // Scenario 2: TD window starts before CSL Window 2 and ends inside it (CSL preempts TD at `cslStart`).
        // CSL Window 2 is around `kCslSyncTime + 2 * kCslPeriodUs` (90000 us).

        cslStart = kCslSyncTime + 2 * kCslPeriodUs - kCslAhead;
        cslEnd   = cslStart + kCslDuration;

        tdStart = cslStart - 2000;
        tdEnd   = cslStart + 2000;

        AdvanceTo(*instance, tdStart);

        config.Clear();
        config.mChannel  = kTdChannel;
        config.mDuration = static_cast<uint32_t>(tdEnd - tdStart);
        config.mInterval = 200000;
        SuccessOrQuit(listener->Start(config));

        // Radio receives on `kTdChannel` during `[tdStart, cslStart)`.
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, cslStart - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        // At `cslStart`, higher-priority CSL preempts TD and switches the radio to `kCslChannel`.
        AdvanceTo(*instance, cslStart);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);

        // Radio remains on `kCslChannel` past `tdEnd` until `cslEnd`.
        AdvanceTo(*instance, tdEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);

        AdvanceTo(*instance, cslEnd - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);

        AdvanceTo(*instance, cslEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        listener->Stop();

        //--------------------------------------------------------------------------------------------------------------
        // Scenario 3: TD window starts before CSL Window 3 and ends after it (TD runs, CSL preempts, then TD resumes).
        // CSL Window 3 is around `kCslSyncTime + 3 * kCslPeriodUs` (130000 us).

        cslStart = kCslSyncTime + 3 * kCslPeriodUs - kCslAhead;
        cslEnd   = cslStart + kCslDuration;

        tdStart = cslStart - 2000;
        tdEnd   = cslEnd + 2500;

        AdvanceTo(*instance, tdStart);

        config.Clear();
        config.mChannel  = kTdChannel;
        config.mDuration = static_cast<uint32_t>(tdEnd - tdStart);
        config.mInterval = 200000;
        SuccessOrQuit(listener->Start(config));

        // Phase 1 (`[tdStart, cslStart)`): radio receives on `kTdChannel`.
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, cslStart - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        // Phase 2 (`[cslStart, cslEnd)`): CSL preempts TD on `kCslChannel`.
        AdvanceTo(*instance, cslStart);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);

        AdvanceTo(*instance, cslEnd - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);

        // Phase 3 (`[cslEnd, tdEnd)`): CSL ends and TD resumes on `kTdChannel` for its remaining tail.
        AdvanceTo(*instance, cslEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, tdEnd - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, tdEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        listener->Stop();

        //--------------------------------------------------------------------------------------------------------------
        // Scenario 4: CSL Window 4 starts before TD window, and TD window ends after CSL Window 4
        // (CSL blocks TD start; TD runs its remaining tail after CSL ends).
        // CSL Window 4 is around `kCslSyncTime + 4 * kCslPeriodUs` (170000 us).
        // Start TD one interval (20000 us) before `cslStart + 2000` so its second window lands at
        // `[cslStart + 2000, cslEnd + 3000)`.

        cslStart = kCslSyncTime + 4 * kCslPeriodUs - kCslAhead;
        cslEnd   = cslStart + kCslDuration;

        tdStart = (cslStart + 2000) - 20000;
        tdEnd   = cslEnd + 3000;

        AdvanceTo(*instance, tdStart);

        config.Clear();
        config.mChannel  = kTdChannel;
        config.mDuration = (kCslDuration - 2000) + 3000;
        config.mInterval = 20000;
        SuccessOrQuit(listener->Start(config));

        // First TD window `[tdStart, tdStart + config.mDuration)` runs before CSL Window 4.
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, tdStart + config.mDuration);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        // Second TD window is `[cslStart + 2000, cslEnd + 3000)`.
        // CSL Window 4 starts at `cslStart` on `kCslChannel` and is not interrupted at `cslStart + 2000`.
        AdvanceTo(*instance, cslStart - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        AdvanceTo(*instance, cslStart);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);
        rxCountBefore = sReceiveChangeCount;

        AdvanceTo(*instance, cslStart + 2000);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);
        VerifyOrQuit(sReceiveChangeCount == rxCountBefore);

        AdvanceTo(*instance, cslEnd - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);
        VerifyOrQuit(sReceiveChangeCount == rxCountBefore);

        // At `cslEnd`, CSL finishes and TD runs its remaining tail `[cslEnd, tdEnd)` on `kTdChannel`.
        AdvanceTo(*instance, cslEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, tdEnd - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, tdEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        listener->Stop();

        //--------------------------------------------------------------------------------------------------------------
        // Scenario 5: CSL Window 5 completely encloses TD window (CSL eclipses TD completely).
        // CSL Window 5 is around `kCslSyncTime + 5 * kCslPeriodUs` (210000 us).
        // Start TD one interval (20000 us) before `cslStart + 1000` with duration 2000 us so its second window
        // `[cslStart + 1000, cslStart + 3000)` lies strictly inside `[cslStart, cslEnd)`.

        cslStart = kCslSyncTime + 5 * kCslPeriodUs - kCslAhead;
        cslEnd   = cslStart + kCslDuration;

        tdStart = (cslStart + 1000) - 20000;

        AdvanceTo(*instance, tdStart);

        config.Clear();
        config.mChannel  = kTdChannel;
        config.mDuration = 2000;
        config.mInterval = 20000;
        SuccessOrQuit(listener->Start(config));

        AdvanceTo(*instance, tdStart + config.mDuration);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        AdvanceTo(*instance, cslStart);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);
        rxCountBefore = sReceiveChangeCount;

        // Throughout `[cslStart, cslEnd)`, the radio remains on `kCslChannel` without switching to `kTdChannel`.
        AdvanceTo(*instance, cslStart + 1000);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);
        VerifyOrQuit(sReceiveChangeCount == rxCountBefore);

        AdvanceTo(*instance, cslStart + 3000);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);
        VerifyOrQuit(sReceiveChangeCount == rxCountBefore);

        AdvanceTo(*instance, cslEnd - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);
        VerifyOrQuit(sReceiveChangeCount == rxCountBefore);

        // At `cslEnd`, both CSL and the enclosed TD window have ended, so the radio sleeps.
        AdvanceTo(*instance, cslEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        listener->Stop();

        //--------------------------------------------------------------------------------------------------------------
        // Scenario 6: TD window and CSL Window 6 start at the exact same timestamp `cslStart`
        // (priority tie-breaking selects CSL first, then TD runs its remaining tail after `cslEnd`).
        // CSL Window 6 is around `kCslSyncTime + 6 * kCslPeriodUs` (250000 us).

        cslStart = kCslSyncTime + 6 * kCslPeriodUs - kCslAhead;
        cslEnd   = cslStart + kCslDuration;

        tdStart = (cslStart + kTimedRxAhead) - 20000;
        tdEnd   = cslEnd + 2000;

        AdvanceTo(*instance, tdStart);

        config.Clear();
        config.mChannel  = kTdChannel;
        config.mDuration = kCslDuration + 2000 - kTimedRxAhead;
        config.mInterval = 20000;
        SuccessOrQuit(listener->Start(config));

        AdvanceTo(*instance, tdStart + config.mDuration);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        // Both CSL Window 6 and the second TD window start at `cslStart`. Higher-priority CSL wins.
        AdvanceTo(*instance, cslStart - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        AdvanceTo(*instance, cslStart);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);

        AdvanceTo(*instance, cslEnd - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kCslChannel);

        // At `cslEnd`, CSL ends and TD runs its remaining 2000 us tail `[cslEnd, tdEnd)` on `kTdChannel`.
        AdvanceTo(*instance, cslEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, tdEnd - 1);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_RECEIVE);
        VerifyOrQuit(sChannel == kTdChannel);

        AdvanceTo(*instance, tdEnd);
        VerifyOrQuit(sRadioState == OT_RADIO_STATE_SLEEP);

        listener->Stop();
        subMac->SetCslParams(0, kCslChannel, Mac::kShortAddrBroadcast, extAddr);

        testFreeInstance(instance);
    }

    printf("TestListenerAndCslScheduling() passed\n");
}

#endif // OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE

#endif // OPENTHREAD_CONFIG_TD_WAKE_LISTENER_ENABLE

#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE

struct InitiatorDoneTracker
{
    uint32_t                 mCount;
    otThreadDirectInitiator *mLastInitiator;
    otError                  mLastError;
    void                    *mLastContext;

    void Clear(void)
    {
        mCount         = 0;
        mLastInitiator = nullptr;
        mLastError     = OT_ERROR_NONE;
        mLastContext   = nullptr;
    }
};

static void HandleInitiatorDone(otThreadDirectInitiator *aInitiator, otError aError, void *aContext)
{
    InitiatorDoneTracker *tracker = static_cast<InitiatorDoneTracker *>(aContext);

    VerifyOrQuit(tracker != nullptr);
    tracker->mCount++;
    tracker->mLastInitiator = aInitiator;
    tracker->mLastError     = aError;
    tracker->mLastContext   = aContext;
}

static void MakeInitiatorKeyMaterial(otThreadDirectKeyMaterial &aMaterial, uint8_t aSeed)
{
    ClearAllBytes(aMaterial);

#if OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    aMaterial.mKeyMaterial.mKeyRef = aSeed;
#else
    for (uint16_t i = 0; i < OT_THREAD_DIRECT_KEY_SIZE; i++)
    {
        aMaterial.mKeyMaterial.mKey.m8[i] = static_cast<uint8_t>((aSeed * 17U) + i + 1U);
    }
#endif
}

static void MakeInitiatorKeyId(otThreadDirectKeyId &aKeyId, uint8_t aSeed)
{
    for (uint16_t i = 0; i < OT_THREAD_DIRECT_KEY_ID_SIZE; i++)
    {
        aKeyId.m8[i] = static_cast<uint8_t>((aSeed << 4) + i + 1U);
    }
}

static uint32_t CountActiveInitiators(otInstance              *aInstance,
                                      otThreadDirectInitiator *aTarget = nullptr,
                                      bool                    *aFound  = nullptr)
{
    otThreadDirectInitiatorIterator iterator;
    otThreadDirectInitiator        *init;
    uint32_t                        count = 0;

    if (aFound != nullptr)
    {
        *aFound = false;
    }

    otThreadDirectInitiatorInitIterator(aInstance, &iterator);

    while ((init = otThreadDirectInitiatorGetNext(&iterator)) != nullptr)
    {
        count++;

        if ((aFound != nullptr) && (init == aTarget))
        {
            *aFound = true;
        }
    }

    return count;
}

void TestInitiatorConfigAndApi(void)
{
    Instance                          *instance;
    otThreadDirectKeyMaterial          keyMat1;
    otThreadDirectKeyMaterial          keyMat2;
    otThreadDirectKeyId                keyId1;
    otThreadDirectKeyId                keyId2;
    otThreadDirectKey                 *key1;
    otThreadDirectKey                 *key2;
    Initiator::Config                  config;
    Initiator::Config                  invalidConfig;
    otThreadDirectInitiatorRequestInfo reqInfo;
    otThreadDirectLinkConfig           linkConfig;
    InitiatorDoneTracker               tracker1;
    InitiatorDoneTracker               tracker2;
    otThreadDirectInitiator           *init1;
    otThreadDirectInitiator           *init2;
    otThreadDirectInitiator           *init3;
    Radio::Time64                      now;
    Radio::Time64                      farNow;
    bool                               found;

    ResetPlatformState(10000000ULL);

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    now = instance->Get<Radio::Radio>().GetNow();

    MakeInitiatorKeyMaterial(keyMat1, 1);
    MakeInitiatorKeyMaterial(keyMat2, 2);
    MakeInitiatorKeyId(keyId1, 1);
    MakeInitiatorKeyId(keyId2, 2);

    key1 = otThreadDirectRegisterKey(instance, &keyMat1, &keyId1);
    key2 = otThreadDirectRegisterKey(instance, &keyMat2, &keyId2);
    VerifyOrQuit(key1 != nullptr);
    VerifyOrQuit(key2 != nullptr);

    // Verify `Config` defaults when cleared (zero-initialized).
    config.Clear();
    VerifyOrQuit(config.GetWakeChannel() == OT_THREAD_DIRECT_INITIATOR_CHANNEL);
    VerifyOrQuit(config.GetLinkChannel() == OT_THREAD_DIRECT_INITIATOR_CHANNEL);
    VerifyOrQuit(config.GetWakeInterval() == OT_THREAD_DIRECT_INITIATOR_INTERVAL);
    VerifyOrQuit(config.GetWakeDuration() == OT_THREAD_DIRECT_INITIATOR_DURATION);
    VerifyOrQuit(config.GetRendezvousTime() == OT_THREAD_DIRECT_INITIATOR_RENDEZVOUS_TIME);
    VerifyOrQuit(config.GetRetryInterval() == OT_THREAD_DIRECT_INITIATOR_RETRY_INTERVAL);
    VerifyOrQuit(config.GetRetryCount() == OT_THREAD_DIRECT_INITIATOR_RETRY_COUNT);
    VerifyOrQuit(config.DetermineStartTime(now) > now);

    // `mKey == nullptr` is invalid.
    VerifyOrQuit(!config.IsValid(now));
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &config) == nullptr);

    config.mKey = key1;
    VerifyOrQuit(config.IsValid(now));

    // Verify `Config` getters with explicit values.
    config.mWakeChannel    = 15;
    config.mWakeInterval   = 15000;
    config.mWakeDuration   = 3090000;
    config.mRendezvousTime = 20;
    VerifyOrQuit(config.GetWakeChannel() == 15);
    VerifyOrQuit(config.GetLinkChannel() == 15);
    VerifyOrQuit(config.GetWakeInterval() == 15000);
    VerifyOrQuit(config.GetWakeDuration() == 3090000);
    VerifyOrQuit(config.GetRendezvousTime() == 20);
    VerifyOrQuit(config.IsValid(now));

    config.mLinkChannel = 22;
    VerifyOrQuit(config.GetLinkChannel() == 22);
    VerifyOrQuit(config.IsValid(now));

    // When `mHasConnParams` is false, `mRetryInterval` and `mRetryCount` are ignored and defaults are returned.
    config.mHasConnParams = false;
    config.mRetryInterval = 99;
    config.mRetryCount    = 99;
    VerifyOrQuit(config.GetRetryInterval() == OT_THREAD_DIRECT_INITIATOR_RETRY_INTERVAL);
    VerifyOrQuit(config.GetRetryCount() == OT_THREAD_DIRECT_INITIATOR_RETRY_COUNT);
    VerifyOrQuit(config.IsValid(now));

    // When `mHasConnParams` is true, `mRetryCount = 0` is valid and `mRetryInterval = 0` uses default.
    config.mHasConnParams = true;
    config.mRetryInterval = 0;
    config.mRetryCount    = 0;
    VerifyOrQuit(config.GetRetryInterval() == OT_THREAD_DIRECT_INITIATOR_RETRY_INTERVAL);
    VerifyOrQuit(config.GetRetryCount() == 0);
    VerifyOrQuit(config.IsValid(now));

    config.mRetryInterval = 16;
    config.mRetryCount    = 15;
    VerifyOrQuit(config.GetRetryInterval() == 16);
    VerifyOrQuit(config.GetRetryCount() == 15);
    VerifyOrQuit(config.IsValid(now));

    // Invalid Connection Parameters when `mHasConnParams` is true.
    invalidConfig                = config;
    invalidConfig.mRetryInterval = 17;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &invalidConfig) == nullptr);

    invalidConfig             = config;
    invalidConfig.mRetryCount = 16;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &invalidConfig) == nullptr);

    // Valid and invalid Wake and Link channel boundaries.
    config.Clear();
    config.mKey         = key1;
    config.mWakeChannel = 11;
    config.mLinkChannel = 26;
    VerifyOrQuit(config.IsValid(now));

    invalidConfig              = config;
    invalidConfig.mWakeChannel = 10;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &invalidConfig) == nullptr);

    invalidConfig.mWakeChannel = 27;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &invalidConfig) == nullptr);

    invalidConfig              = config;
    invalidConfig.mLinkChannel = 10;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &invalidConfig) == nullptr);

    invalidConfig.mLinkChannel = 27;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &invalidConfig) == nullptr);

    // `kMaxInterval` boundary.
    config.Clear();
    config.mKey          = key1;
    config.mWakeInterval = Initiator::Config::kMaxInterval;
    VerifyOrQuit(config.IsValid(now));

    invalidConfig               = config;
    invalidConfig.mWakeInterval = Initiator::Config::kMaxInterval + 1;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &invalidConfig) == nullptr);

    // `mStartTime` validation and `DetermineStartTime()` alignment for past, current, and future values.
    config.Clear();
    config.mKey          = key1;
    config.mWakeInterval = 15000;
    config.mStartTime    = now;
    VerifyOrQuit(config.IsValid(now));
    VerifyOrQuit(config.DetermineStartTime(now) == now);

    farNow            = 5000000000000ULL;
    config.mStartTime = farNow - 100ULL * 15000;
    VerifyOrQuit(config.IsValid(farNow));
    VerifyOrQuit(config.DetermineStartTime(farNow) == farNow);

    config.mStartTime = farNow - (1000000ULL * 15000 + 4321);
    VerifyOrQuit(config.IsValid(farNow));
    VerifyOrQuit(config.DetermineStartTime(farNow) == farNow + (15000 - 4321));

    config.mStartTime = now + Initiator::Config::kMaxFutureStartOffset;
    VerifyOrQuit(config.IsValid(now));
    VerifyOrQuit(config.DetermineStartTime(now) == now + Initiator::Config::kMaxFutureStartOffset);

    invalidConfig            = config;
    invalidConfig.mStartTime = now + Initiator::Config::kMaxFutureStartOffset + 1;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &invalidConfig) == nullptr);

    invalidConfig.mStartTime = Radio::kMaxTime64;
    VerifyOrQuit(!invalidConfig.IsValid(now));
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &invalidConfig) == nullptr);

    // Verify empty iterator initially.
    VerifyOrQuit(CountActiveInitiators(instance) == 0);

    // Start multiple concurrent initiators across `key1` and `key2`.
    tracker1.Clear();
    tracker2.Clear();

    config.Clear();
    config.mKey                 = key1;
    config.mDoneCallback        = HandleInitiatorDone;
    config.mDoneCallbackContext = &tracker1;

    init1 = otThreadDirectInitiatorStart(instance, &config);
    VerifyOrQuit(init1 != nullptr);
    VerifyOrQuit(otThreadDirectInitiatorGetInstance(init1) == instance);
    VerifyOrQuit(otThreadDirectInitiatorGetRequestInfo(init1, &reqInfo) == OT_ERROR_NOT_FOUND);

    ClearAllBytes(linkConfig);
    VerifyOrQuit(otThreadDirectInitiatorEstablishLink(init1, &linkConfig) == nullptr);

    init2 = otThreadDirectInitiatorStart(instance, &config);
    VerifyOrQuit(init2 != nullptr);
    VerifyOrQuit(init2 != init1);

    config.mKey                 = key2;
    config.mDoneCallbackContext = &tracker2;
    init3                       = otThreadDirectInitiatorStart(instance, &config);
    VerifyOrQuit(init3 != nullptr);

    VerifyOrQuit(CountActiveInitiators(instance, init1, &found) == 3);
    VerifyOrQuit(found);
    VerifyOrQuit(CountActiveInitiators(instance, init2, &found) == 3);
    VerifyOrQuit(found);
    VerifyOrQuit(CountActiveInitiators(instance, init3, &found) == 3);
    VerifyOrQuit(found);

    // Stopping `init1` removes it without invoking `mDoneCallback`.
    otThreadDirectInitiatorStop(init1);
    VerifyOrQuit(tracker1.mCount == 0);
    VerifyOrQuit(CountActiveInitiators(instance, init1, &found) == 2);
    VerifyOrQuit(!found);

    // Unregistering `key1` aborts `init2` with `OT_ERROR_ABORT`, leaving `init3` (on `key2`) active.
    otThreadDirectUnregisterKey(instance, key1);
    VerifyOrQuit(tracker1.mCount == 1);
    VerifyOrQuit(tracker1.mLastInitiator == init2);
    VerifyOrQuit(tracker1.mLastError == OT_ERROR_ABORT);
    VerifyOrQuit(tracker1.mLastContext == &tracker1);
    VerifyOrQuit(tracker2.mCount == 0);
    VerifyOrQuit(CountActiveInitiators(instance, init3, &found) == 1);
    VerifyOrQuit(found);

    // Starting with an unregistered key pointer must fail.
    invalidConfig.Clear();
    invalidConfig.mKey = key1;
    VerifyOrQuit(otThreadDirectInitiatorStart(instance, &invalidConfig) == nullptr);

    otThreadDirectInitiatorStop(init3);
    VerifyOrQuit(tracker2.mCount == 0);
    VerifyOrQuit(CountActiveInitiators(instance) == 0);

#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_MAX_CONCURRENT != 0
    // Verify max concurrent limit and reuse after `Stop()`.
    {
        static constexpr uint16_t kMaxCount = OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_MAX_CONCURRENT;

        otThreadDirectInitiator *inits[kMaxCount];

        config.Clear();
        config.mKey = key2;

        for (uint16_t i = 0; i < kMaxCount; i++)
        {
            inits[i] = otThreadDirectInitiatorStart(instance, &config);
            VerifyOrQuit(inits[i] != nullptr);
        }

        VerifyOrQuit(otThreadDirectInitiatorStart(instance, &config) == nullptr);

        otThreadDirectInitiatorStop(inits[0]);
        inits[0] = otThreadDirectInitiatorStart(instance, &config);
        VerifyOrQuit(inits[0] != nullptr);

        for (uint16_t i = 0; i < kMaxCount; i++)
        {
            otThreadDirectInitiatorStop(inits[i]);
        }

        VerifyOrQuit(CountActiveInitiators(instance) == 0);
    }
#endif

    // Leave an active initiator running to exercise `~InitiatorManager()` cleanup without invoking `mDoneCallback`.
    tracker2.Clear();
    config.Clear();
    config.mKey                 = key2;
    config.mDoneCallback        = HandleInitiatorDone;
    config.mDoneCallbackContext = &tracker2;

    init1 = otThreadDirectInitiatorStart(instance, &config);
    VerifyOrQuit(init1 != nullptr);
    VerifyOrQuit(CountActiveInitiators(instance) == 1);

    testFreeInstance(instance);
    VerifyOrQuit(tracker2.mCount == 0);

    printf("TestInitiatorConfigAndApi() passed\n");
}

#endif // OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE

#if OT_CONFIG_THREAD_DIRECT_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE

class UnitTester
{
public:
    static void SetKeyFrameCounter(Key &aKey, uint32_t aFrameCounter) { aKey.SetFrameCounters(aFrameCounter); }
};

static void BuildTestTxFrame(Mac::TxFrame          &aTxFrame,
                             uint8_t               *aPsduBuf,
                             const Mac::ExtAddress &aSrcExtAddr,
                             const Mac::ExtAddress &aDstExtAddr,
                             bool                   aSuppressSequence,
                             const uint8_t         *aPayload,
                             uint16_t               aPayloadLen)
{
    Mac::TxFrame::BuildInfo      buildInfo;
    Mac::TxFrame::PayloadBuilder payloadBuilder;

    ClearAllBytes(aTxFrame);
    aTxFrame.mPsdu = aPsduBuf;

    buildInfo.mType             = Mac::Frame::kTypeMacCmd;
    buildInfo.mVersion          = Mac::Frame::kVersion2015;
    buildInfo.mSecurityLevel    = Mac::Frame::kSecurityEncMic32;
    buildInfo.mKeyIdMode        = Mac::Frame::kKeyIdMode2;
    buildInfo.mSuppressSequence = aSuppressSequence;
    buildInfo.mAddrs.mSource.SetExtended(aSrcExtAddr);
    buildInfo.mAddrs.mDestination.SetExtended(aDstExtAddr);

    aTxFrame.PrepareHeaders(buildInfo, payloadBuilder);
    SuccessOrQuit(payloadBuilder.AppendBytes(aPayload, aPayloadLen));
    aTxFrame.FinishPayload(payloadBuilder);
}

void TestKeyFinalizeTxFrame(void)
{
    static const uint8_t kPayload[] = {0xaa, 0xbb, 0xcc, 0xdd};

    Instance                 *instance;
    otThreadDirectKeyMaterial keyMat;
    otThreadDirectKeyId       keyId;
    otThreadDirectKey        *otKey;
    Key                      *key;
    Mac::ExtAddress           srcExtAddr;
    Mac::ExtAddress           dstExtAddr;
    uint8_t                   psduBuf[Radio::kFrameMaxSize];
    Mac::TxFrame              txFrame;
    Mac::RxFrame              rxFrame;
    Mac::RxFrame::ParseInfo   rxInfo;
    KeyId                     parsedKeyId;
    uint8_t                   seq1;

    instance = testInitInstance();
    VerifyOrQuit(instance != nullptr);

    ClearAllBytes(keyMat);

    for (uint16_t i = 0; i < OT_THREAD_DIRECT_KEY_SIZE; i++)
    {
        keyMat.mKeyMaterial.mKey.m8[i] = static_cast<uint8_t>(0x10u + i);
    }

    for (uint16_t i = 0; i < OT_THREAD_DIRECT_KEY_ID_SIZE; i++)
    {
        keyId.m8[i] = static_cast<uint8_t>(0x50u + i);
    }

    otKey = otThreadDirectRegisterKey(instance, &keyMat, &keyId);
    VerifyOrQuit(otKey != nullptr);
    key = AsCoreTypePtr(otKey);

    VerifyOrQuit(!key->IsFrameCounterExhausted());
    VerifyOrQuit(key->GetFrameCounter() == 0);

    srcExtAddr = instance->Get<Mac::SubMac>().GetExtAddress();
    dstExtAddr.Clear();
    dstExtAddr.m8[0] = 0x12;
    dstExtAddr.m8[7] = 0x34;

    // 1. Sequence number present: assigns DSN, writes Key ID + frame counter 0, encrypts, clears AES key.
    BuildTestTxFrame(txFrame, psduBuf, srcExtAddr, dstExtAddr, /* aSuppressSequence */ false, kPayload,
                     sizeof(kPayload));
    SuccessOrQuit(key->FinalizeTxFrame(txFrame));
    VerifyOrQuit(txFrame.mInfo.mTxInfo.mAesKey == nullptr);
    VerifyOrQuit(key->GetFrameCounter() == 1);

    ClearAllBytes(rxFrame);
    rxFrame.mPsdu   = txFrame.mPsdu;
    rxFrame.mLength = txFrame.mLength;
    SuccessOrQuit(rxInfo.ParseFrom(rxFrame, Mac::Frame::kParseFully));
    VerifyOrQuit(rxInfo.mIsSeqNumPresent);
    VerifyOrQuit(rxInfo.mFrameCounter == 0);
    SuccessOrQuit(parsedKeyId.ReadFrom(rxInfo));
    VerifyOrQuit(key->HasId(parsedKeyId));
    SuccessOrQuit(rxInfo.ProcessReceiveAesCcm(srcExtAddr, key->GetKeyMaterial()));
    VerifyOrQuit(rxInfo.mPayload.GetLength() == sizeof(kPayload));
    VerifyOrQuit(memcmp(rxInfo.mPayload.GetBytes(), kPayload, sizeof(kPayload)) == 0);
    seq1 = rxInfo.mSequenceNum;

    // 2. Sequence number suppressed: does not consume a DSN from `SeqNumAssigner`, uses frame counter 1.
    BuildTestTxFrame(txFrame, psduBuf, srcExtAddr, dstExtAddr, /* aSuppressSequence */ true, kPayload,
                     sizeof(kPayload));
    SuccessOrQuit(key->FinalizeTxFrame(txFrame));
    VerifyOrQuit(txFrame.mInfo.mTxInfo.mAesKey == nullptr);
    VerifyOrQuit(key->GetFrameCounter() == 2);

    ClearAllBytes(rxFrame);
    rxFrame.mPsdu   = txFrame.mPsdu;
    rxFrame.mLength = txFrame.mLength;
    SuccessOrQuit(rxInfo.ParseFrom(rxFrame, Mac::Frame::kParseFully));
    VerifyOrQuit(!rxInfo.mIsSeqNumPresent);
    VerifyOrQuit(rxInfo.mFrameCounter == 1);
    SuccessOrQuit(parsedKeyId.ReadFrom(rxInfo));
    VerifyOrQuit(key->HasId(parsedKeyId));
    SuccessOrQuit(rxInfo.ProcessReceiveAesCcm(srcExtAddr, key->GetKeyMaterial()));
    VerifyOrQuit(rxInfo.mPayload.GetLength() == sizeof(kPayload));
    VerifyOrQuit(memcmp(rxInfo.mPayload.GetBytes(), kPayload, sizeof(kPayload)) == 0);

    // 3. Next sequence-present frame gets `seq1 + 1` and frame counter 2.
    BuildTestTxFrame(txFrame, psduBuf, srcExtAddr, dstExtAddr, /* aSuppressSequence */ false, kPayload,
                     sizeof(kPayload));
    SuccessOrQuit(key->FinalizeTxFrame(txFrame));
    VerifyOrQuit(txFrame.mInfo.mTxInfo.mAesKey == nullptr);
    VerifyOrQuit(key->GetFrameCounter() == 3);

    ClearAllBytes(rxFrame);
    rxFrame.mPsdu   = txFrame.mPsdu;
    rxFrame.mLength = txFrame.mLength;
    SuccessOrQuit(rxInfo.ParseFrom(rxFrame, Mac::Frame::kParseFully));
    VerifyOrQuit(rxInfo.mIsSeqNumPresent);
    VerifyOrQuit(rxInfo.mSequenceNum == static_cast<uint8_t>(seq1 + 1));
    VerifyOrQuit(rxInfo.mFrameCounter == 2);

    // 4. Unparseable, unsecured, or non-Mode-2 frames fail with `kErrorParse` without advancing frame counter.
    ClearAllBytes(txFrame);
    txFrame.mPsdu   = psduBuf;
    txFrame.mLength = 0;
    VerifyOrQuit(key->FinalizeTxFrame(txFrame) == kErrorParse);
    VerifyOrQuit(key->GetFrameCounter() == 3);

    {
        Mac::TxFrame::BuildInfo      buildInfo;
        Mac::TxFrame::PayloadBuilder payloadBuilder;

        // Unsecured frame.
        ClearAllBytes(txFrame);
        txFrame.mPsdu               = psduBuf;
        buildInfo.mType             = Mac::Frame::kTypeMacCmd;
        buildInfo.mVersion          = Mac::Frame::kVersion2015;
        buildInfo.mSecurityLevel    = Mac::Frame::kSecurityNone;
        buildInfo.mSuppressSequence = false;
        buildInfo.mAddrs.mSource.SetExtended(srcExtAddr);
        buildInfo.mAddrs.mDestination.SetExtended(dstExtAddr);
        txFrame.PrepareHeaders(buildInfo, payloadBuilder);
        SuccessOrQuit(payloadBuilder.AppendBytes(kPayload, sizeof(kPayload)));
        txFrame.FinishPayload(payloadBuilder);
        VerifyOrQuit(key->FinalizeTxFrame(txFrame) == kErrorParse);
        VerifyOrQuit(key->GetFrameCounter() == 3);

        // Non-Mode-2 secured frame (`kKeyIdMode1`).
        ClearAllBytes(txFrame);
        txFrame.mPsdu            = psduBuf;
        buildInfo.mSecurityLevel = Mac::Frame::kSecurityEncMic32;
        buildInfo.mKeyIdMode     = Mac::Frame::kKeyIdMode1;
        txFrame.PrepareHeaders(buildInfo, payloadBuilder);
        SuccessOrQuit(payloadBuilder.AppendBytes(kPayload, sizeof(kPayload)));
        txFrame.FinishPayload(payloadBuilder);
        VerifyOrQuit(key->FinalizeTxFrame(txFrame) == kErrorParse);
        VerifyOrQuit(key->GetFrameCounter() == 3);
    }

    // 5. Exhausted frame counter fails with `kErrorFailed`.
    UnitTester::SetKeyFrameCounter(*key, NumericLimits<uint32_t>::kMax);
    VerifyOrQuit(key->IsFrameCounterExhausted());
    BuildTestTxFrame(txFrame, psduBuf, srcExtAddr, dstExtAddr, /* aSuppressSequence */ false, kPayload,
                     sizeof(kPayload));
    VerifyOrQuit(key->FinalizeTxFrame(txFrame) == kErrorFailed);
    VerifyOrQuit(key->GetFrameCounter() == NumericLimits<uint32_t>::kMax);

    testFreeInstance(instance);

    printf("TestKeyFinalizeTxFrame() passed\n");
}

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE

} // namespace ThreadDirect
} // namespace ot

int main(void)
{
#if OT_CONFIG_THREAD_DIRECT_ENABLE
    ot::ThreadDirect::TestTimeWindow();
    ot::ThreadDirect::TestRadioAvailabilityInitAndUnspecified();
    ot::ThreadDirect::TestRadioAvailabilityIsAvailableAt();
    ot::ThreadDirect::TestRadioAvailabilityIsAvailableIn();
    ot::ThreadDirect::TestRadioAvailabilityFindNextAvailableWindow();
    ot::ThreadDirect::TestRadioAvailabilityCompare();
    ot::ThreadDirect::TestRadioAvailabilityRebaseStartTime();
    ot::ThreadDirect::TestSlotGridSyncToStrideBoundary();
    ot::ThreadDirect::TestSlotGridIsAlignedWith();
    ot::ThreadDirect::TestLocalRadioAvailability();
    ot::ThreadDirect::TestListenScheduleInit();
    ot::ThreadDirect::TestListenScheduleFindNextListenWindow();
    ot::ThreadDirect::TestListenScheduleRebaseStartTime();
    ot::ThreadDirect::TestListenScheduleRebaseTo();
#if OPENTHREAD_CONFIG_TD_WAKE_LISTENER_ENABLE
    ot::ThreadDirect::TestListenerConfigAndApi();
    ot::ThreadDirect::TestListenerPeriodicWindows();
#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
    ot::ThreadDirect::TestListenerAndCslScheduling();
#endif
#endif
#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE
    ot::ThreadDirect::TestInitiatorConfigAndApi();
#endif
#if !OPENTHREAD_CONFIG_PLATFORM_KEY_REFERENCES_ENABLE
    ot::ThreadDirect::TestKeyFinalizeTxFrame();
#endif

    printf("All tests passed\n");
#else
    printf("Thread Direct is not enabled\n");
#endif

    return 0;
}
