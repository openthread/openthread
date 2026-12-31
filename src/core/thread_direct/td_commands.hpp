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
 *   This file includes definitions for Thread Direct Command Frames.
 */

#ifndef OT_CORE_THREAD_DIRECT_TD_COMMANDS_HPP_
#define OT_CORE_THREAD_DIRECT_TD_COMMANDS_HPP_

#include "openthread-core-config.h"

#if OT_CONFIG_THREAD_DIRECT_ENABLE

#include <openthread/thread_direct_initiator.h>

#include "common/clearable.hpp"
#include "common/error.hpp"
#include "common/frame_builder.hpp"
#include "common/frame_data.hpp"
#include "common/num_utils.hpp"
#include "mac/mac_types.hpp"
#include "radio/radio.hpp"
#include "thread_direct/td_types.hpp"

namespace ot {
namespace ThreadDirect {

/**
 * Defines utility helpers shared across Thread Direct MAC command classes.
 */
class CommandUtils
{
protected:
    enum SubCmdId : uint8_t
    {
        kSubCmdWake         = 0x01,
        kSubCmdLinkRequest  = 0x02,
        kSubCmdLinkResponse = 0x03,
        kSubCmdLinkAccept   = 0x04,
        kSubCmdLinkUpdate   = 0x05,
    };

    // Slot Definition
    static constexpr uint16_t kSlotOffsetMask   = (0x3fff << 0);
    static constexpr uint16_t kSlotReservedMask = (0x3 << 14);
    static constexpr uint16_t kMaxSlotOffset    = SlotGrid::kStrideDuration - 1;

    // RAM
    static constexpr uint8_t kRamSlotDurationMask = (1 << 7);
    static constexpr uint8_t kRamBitLengthMask    = (0x7f << 0);

    // SLW
    static constexpr uint8_t kSlwMinDurationMask      = (0xf << 4);
    static constexpr uint8_t kSlwExtendedDurationMask = (0xf << 0);

    CommandUtils(void) = delete;

    static Error ParseCommandHeader(SubCmdId aSubCmdId, FrameData &aPayloadData);
    static Error AppendCommandHeader(SubCmdId aSubCmdId, FrameBuilder &aBuilder);

    static Error ParseRamAndSlw(FrameData         &aPayloadData,
                                Radio::Time64      aFrameTimestamp,
                                RadioAvailability *aRadioAvailability,
                                ListenSchedule    *aListenSchedule);
    static Error AppendRamAndSlw(FrameBuilder      &aBuilder,
                                 Radio::Time64      aFrameTimestamp,
                                 RadioAvailability *aRadioAvailability,
                                 ListenSchedule    *aListenSchedule);

    static Error ParseClockAccuracy(FrameData &aPayloadData, Radio::ClockAccuracy &aClockAccuracy);
    static Error AppendClockAccuracy(FrameBuilder &aBuilder, const Radio::ClockAccuracy &aClockAccuracy);

private:
    static Error ParseSlotDefinition(FrameData &aPayloadData, Radio::Time64 aFrameTimestamp, Radio::Time64 &aStartTime);
    static Error AppendSlotDefinition(FrameBuilder &aBuilder, Radio::Time64 aFrameTimestamp, const SlotGrid &aSlotGrid);

    static Error ParseRam(FrameData &aPayloadData, Radio::Time64 aStartTime, RadioAvailability &aRadioAvailability);
    static Error AppendRam(FrameBuilder &aBuilder, const RadioAvailability &aRadioAvailability);

    static Error ParseSlw(FrameData &aPayloadData, Radio::Time64 aStartTime, ListenSchedule &aListenSchedule);
    static Error AppendSlw(FrameBuilder &aBuilder, const ListenSchedule &aListenSchedule);
};

/**
 * Defines constants and payload structures for the Thread Direct Wake Command.
 */
class WakeCommand : private CommandUtils
{
public:
    /**
     * Defines Action Select values for the Wake Command.
     */
    enum ActionSelect : uint8_t
    {
        kActionEstablishLink = 0x00, ///< TD Link Establishment.
    };

    /**
     * Indicates whether a given Retry Interval value is within the valid range.
     *
     * @param[in] aRetryInterval  The Retry Interval value to check.
     *
     * @retval TRUE   @p aRetryInterval is valid.
     * @retval FALSE  @p aRetryInterval is not valid.
     */
    static constexpr bool IsRetryIntervalValid(uint8_t aRetryInterval)
    {
        return IsValueInRange(aRetryInterval, kMinRetryInterval, kMaxRetryInterval);
    }

    /**
     * Indicates whether a given Retry Count value is within the valid range.
     *
     * @param[in] aRetryCount  The Retry Count value to check.
     *
     * @retval TRUE   @p aRetryCount is valid.
     * @retval FALSE  @p aRetryCount is not valid.
     */
    static constexpr bool IsRetryCountValid(uint8_t aRetryCount) { return (aRetryCount <= kMaxRetryCount); }

    /**
     * Converts a Rendezvous Time value to microseconds.
     *
     * @param[in] aRendezvousTime  The Rendezvous Time in units of 625 microseconds.
     *
     * @returns The Rendezvous Time in microseconds.
     */
    static constexpr uint32_t RendezvousTimeToUsec(uint8_t aRendezvousTime)
    {
        return static_cast<uint32_t>(aRendezvousTime) * kRendezvousTimeUnit;
    }

    /**
     * Converts a Retry Interval value to microseconds.
     *
     * @param[in] aRetryInterval  The Retry Interval in units of 2.5 milliseconds.
     *
     * @returns The Retry Interval in microseconds.
     */
    static constexpr uint32_t RetryIntervalToUsec(uint8_t aRetryInterval)
    {
        return static_cast<uint32_t>(aRetryInterval) * kRetryIntervalUnit;
    }

    /**
     * Represents the Wake Command payload information.
     */
    struct Info : public Clearable<Info>
    {
        /**
         * Validates the Wake Command `Info`.
         *
         * Checks that `mRetryInterval` and `mRetryCount` are within valid ranges when `mHasConnParams` is set, and
         * that `mChannel` is a valid radio channel when `mHasChannel` is set.
         *
         * @retval TRUE   The Wake Command info is valid.
         * @retval FALSE  One or more Wake Command info fields are invalid.
         */
        bool IsValid(void) const;

        /**
         * Parses the Wake Command payload from a given `FrameData`.
         *
         * Parses the fields as-is from @p aPayloadData without validating their values (callers can use `IsValid()` to
         * check validity).
         *
         * @param[in] aPayloadData  The frame payload data starting at the MAC Command ID.
         *
         * @retval kErrorNone   Successfully parsed the Wake Command payload.
         * @retval kErrorParse  Failed to parse the command header or a required parameter was truncated.
         */
        Error ParseFrom(const FrameData &aPayloadData);

        /**
         * Encodes the Wake Command payload into a `FrameBuilder`.
         *
         * Encodes the header and any present fields as-is without calling `IsValid()`.
         *
         * @param[in,out] aBuilder  The frame builder to append the Wake Command to.
         *
         * @retval kErrorNone    Successfully encoded the Wake Command.
         * @retval kErrorNoBufs  Insufficient space remaining in @p aBuilder.
         */
        Error PrepareIn(FrameBuilder &aBuilder) const;

        /**
         * Gets the effective Rendezvous Time (returning the default Rendezvous Time if `mHasRendezvousTime` is
         * `FALSE`).
         *
         * @returns The effective Rendezvous Time (in units of 625 us).
         */
        uint8_t GetRendezvousTime(void) const { return mHasRendezvousTime ? mRendezvousTime : kDefaultRendezvousTime; }

        /**
         * Gets the effective Retry Interval (returning the default Retry Interval if `mHasConnParams` is `FALSE`).
         *
         * @returns The effective Retry Interval (in units of 2.5 ms).
         */
        uint8_t GetRetryInterval(void) const { return mHasConnParams ? mRetryInterval : kDefaultRetryInterval; }

        /**
         * Gets the effective Retry Count (returning the default Retry Count if `mHasConnParams` is `FALSE`).
         *
         * @returns The effective Retry Count.
         */
        uint8_t GetRetryCount(void) const { return mHasConnParams ? mRetryCount : kDefaultRetryCount; }

        /**
         * Gets the effective RX channel (returning @p aDefaultChannel if `mHasChannel` is `FALSE`).
         *
         * @param[in] aDefaultChannel  The default channel to return when `mHasChannel` is `FALSE`.
         *
         * @returns The effective RX channel.
         */
        uint8_t GetChannelOr(uint8_t aDefaultChannel) const { return mHasChannel ? mChannel : aDefaultChannel; }

        /**
         * Gets the effective Action Select value (returning `kActionEstablishLink` if `mHasActionSelect` is `FALSE`).
         *
         * @returns The effective Action Select value.
         */
        uint8_t GetActionSelect(void) const { return mHasActionSelect ? mActionSelect : kDefaultActionSelect; }

        bool    mHasRendezvousTime : 1; ///< Whether Rendezvous Time is present.
        bool    mHasConnParams : 1;     ///< Whether Connection Parameters are present.
        bool    mHasChannel : 1;        ///< Whether Channel is present.
        bool    mHasActionSelect : 1;   ///< Whether Action Select is present.
        uint8_t mRendezvousTime;        ///< Rendezvous Time (in units of 625 us) when `mHasRendezvousTime`.
        uint8_t mRetryInterval;         ///< Retry Interval when `mHasConnParams`.
        uint8_t mRetryCount;            ///< Retry Count when `mHasConnParams`.
        uint8_t mChannel;               ///< RX channel when `mHasChannel`.
        uint8_t mActionSelect;          ///< Action Select when `mHasActionSelect`.
    };

private:
    static constexpr uint8_t kFlagRendezvousTime = (1 << 7);
    static constexpr uint8_t kFlagConnParams     = (1 << 6);
    static constexpr uint8_t kFlagChannel        = (1 << 5);
    static constexpr uint8_t kFlagActionSelect   = (1 << 4);

    static constexpr uint8_t  kRetryIntervalMask     = (0xf << 4);
    static constexpr uint8_t  kRetryCountMask        = (0xf << 0);
    static constexpr uint8_t  kDefaultRendezvousTime = OT_THREAD_DIRECT_INITIATOR_RENDEZVOUS_TIME;
    static constexpr uint8_t  kDefaultRetryInterval  = OT_THREAD_DIRECT_INITIATOR_RETRY_INTERVAL;
    static constexpr uint8_t  kDefaultRetryCount     = OT_THREAD_DIRECT_INITIATOR_RETRY_COUNT;
    static constexpr uint8_t  kDefaultActionSelect   = kActionEstablishLink;
    static constexpr uint8_t  kMinRetryInterval      = 1;
    static constexpr uint8_t  kMaxRetryInterval      = 16;
    static constexpr uint8_t  kMaxRetryCount         = 15;
    static constexpr uint32_t kRendezvousTimeUnit    = SlotGrid::kSlotDuration;
    static constexpr uint32_t kRetryIntervalUnit     = 2500;
};

/**
 * Defines constants and payload structures for the Thread Direct Link Request Command.
 */
class LinkRequestCommand : private CommandUtils
{
public:
    /**
     * Represents the Link Request Command payload information.
     */
    struct Info : public Clearable<Info>
    {
        /**
         * Validates the Link Request Command `Info`.
         *
         * Checks that `mRadioAvailability` is specified when `mHasRam` is set, and that `mChannel` is a valid radio
         * channel when `mHasChannel` is set.
         *
         * @retval TRUE   The Link Request Command info is valid.
         * @retval FALSE  One or more Link Request Command info fields are invalid.
         */
        bool IsValid(void) const;

        /**
         * Parses the Link Request Command payload from a given `FrameData`.
         *
         * Parses the fields from @p aPayloadData. Slot definition and RAM wire constraints are checked during parsing
         * (callers can use `IsValid()` to check remaining field validity, such as `mChannel`).
         *
         * @param[in] aPayloadData     The frame payload data starting at the MAC Command ID.
         * @param[in] aFrameTimestamp  The frame SFD-end timestamp in microseconds (used to compute slot start time).
         *
         * @retval kErrorNone   Successfully parsed the Link Request Command payload.
         * @retval kErrorParse  Failed to parse the command header or a field was truncated or malformed.
         */
        Error ParseFrom(const FrameData &aPayloadData, Radio::Time64 aFrameTimestamp);

        /**
         * Encodes the Link Request Command payload into a `FrameBuilder`.
         *
         * Encodes the header, required fields, and any present optional fields without calling `IsValid()`. When
         * `mHasRam` is set, `mRadioAvailability` must be specified and is rebased to @p aFrameTimestamp.
         *
         * @param[in,out] aBuilder         The frame builder to append the Link Request Command to.
         * @param[in]     aFrameTimestamp  The frame SFD-end timestamp in microseconds (used to compute slot offset).
         *
         * @retval kErrorNone         Successfully encoded the Link Request Command.
         * @retval kErrorInvalidArgs  `mHasRam` is set but `mRadioAvailability` is not specified.
         * @retval kErrorNoBufs       Insufficient space remaining in @p aBuilder.
         */
        Error PrepareIn(FrameBuilder &aBuilder, Radio::Time64 aFrameTimestamp);

        bool                 mHasRam : 1;           ///< Whether Radio Availability Mask is present.
        bool                 mHasClockAccuracy : 1; ///< Whether Clock Accuracy is present.
        bool                 mHasChannel : 1;       ///< Whether Channel is present.
        uint8_t              mChannel;              ///< Channel when `mHasChannel`.
        uint32_t             mEchoedFrameCounter;   ///< Echoed peer frame counter (always present).
        RadioAvailability    mRadioAvailability;    ///< Radio Availability Mask when `mHasRam`.
        Radio::ClockAccuracy mClockAccuracy;        ///< Clock accuracy and uncertainty when `mHasClockAccuracy`.
    };

private:
    static constexpr uint8_t kFlagRam           = (1 << 7);
    static constexpr uint8_t kFlagClockAccuracy = (1 << 6);
    static constexpr uint8_t kFlagChannel       = (1 << 5);
};

/**
 * Defines constants and payload structures for the Thread Direct Link Response Command.
 */
class LinkResponseCommand : private CommandUtils
{
public:
    /**
     * Represents the Link Response Command payload information.
     */
    struct Info : public Clearable<Info>
    {
        /**
         * Validates the Link Response Command `Info`.
         *
         * Checks that `mRadioAvailability` is specified when `mHasRam` is set, that `mListenSchedule` is specified
         * when `mHasSlw` is set, and that both are stride-aligned when both are present.
         *
         * @retval TRUE   The Link Response Command info is valid.
         * @retval FALSE  One or more Link Response Command info fields are invalid.
         */
        bool IsValid(void) const;

        /**
         * Parses the Link Response Command payload from a given `FrameData`.
         *
         * @param[in] aPayloadData     The frame payload data starting at the MAC Command ID.
         * @param[in] aFrameTimestamp  The frame SFD-end timestamp in microseconds (used to compute slot start time).
         *
         * @retval kErrorNone   Successfully parsed the Link Response Command payload.
         * @retval kErrorParse  Failed to parse the command header or a field was truncated or malformed.
         */
        Error ParseFrom(const FrameData &aPayloadData, Radio::Time64 aFrameTimestamp);

        /**
         * Encodes the Link Response Command payload into a `FrameBuilder`.
         *
         * Encodes the header, required fields, and any present optional fields without calling `IsValid()`. When
         * `mHasRam` or `mHasSlw` is set, the corresponding schedule must be specified and is rebased to
         * @p aFrameTimestamp.
         *
         * @param[in,out] aBuilder         The frame builder to append the Link Response Command to.
         * @param[in]     aFrameTimestamp  The frame SFD-end timestamp in microseconds (used to compute slot offset).
         *
         * @retval kErrorNone         Successfully encoded the Link Response Command.
         * @retval kErrorInvalidArgs  A flagged schedule is not specified, or RAM and SLW are not stride-aligned.
         * @retval kErrorNoBufs       Insufficient space remaining in @p aBuilder.
         */
        Error PrepareIn(FrameBuilder &aBuilder, Radio::Time64 aFrameTimestamp);

        bool                 mHasRam : 1;                 ///< Whether Radio Availability Mask is present.
        bool                 mHasSlw : 1;                 ///< Whether Scheduled Listen Window is present.
        bool                 mHasClockAccuracy : 1;       ///< Whether Clock Accuracy is present.
        bool                 mHasSupervisionInterval : 1; ///< Whether Supervision Interval is present.
        uint8_t              mSupervisionInterval;        ///< Supervision interval when `mHasSupervisionInterval`.
        uint32_t             mEchoedFrameCounter;         ///< Echoed peer frame counter (always present).
        RadioAvailability    mRadioAvailability;          ///< Radio Availability Mask when `mHasRam`.
        ListenSchedule       mListenSchedule;             ///< Scheduled Listen Window when `mHasSlw`.
        Radio::ClockAccuracy mClockAccuracy;              ///< Clock accuracy and uncertainty when `mHasClockAccuracy`.
    };

private:
    static constexpr uint8_t kFlagRam                 = (1 << 7);
    static constexpr uint8_t kFlagSlw                 = (1 << 6);
    static constexpr uint8_t kFlagClockAccuracy       = (1 << 5);
    static constexpr uint8_t kFlagSupervisionInterval = (1 << 4);
};

/**
 * Defines constants and payload structures for the Thread Direct Link Accept Command.
 */
class LinkAcceptCommand : private CommandUtils
{
public:
    /**
     * Represents the Link Accept Command payload information.
     */
    struct Info : public Clearable<Info>
    {
        /**
         * Validates the Link Accept Command `Info`.
         *
         * Checks that `mListenSchedule` is specified when `mHasSlw` is set.
         *
         * @retval TRUE   The Link Accept Command info is valid.
         * @retval FALSE  One or more Link Accept Command info fields are invalid.
         */
        bool IsValid(void) const;

        /**
         * Parses the Link Accept Command payload from a given `FrameData`.
         *
         * @param[in] aPayloadData     The frame payload data starting at the MAC Command ID.
         * @param[in] aFrameTimestamp  The frame SFD-end timestamp in microseconds (used to compute slot start time).
         *
         * @retval kErrorNone   Successfully parsed the Link Accept Command payload.
         * @retval kErrorParse  Failed to parse the command header or a field was truncated or malformed.
         */
        Error ParseFrom(const FrameData &aPayloadData, Radio::Time64 aFrameTimestamp);

        /**
         * Encodes the Link Accept Command payload into a `FrameBuilder`.
         *
         * When `mHasSlw` is set, `mListenSchedule` must be specified and is rebased to @p aFrameTimestamp.
         *
         * @param[in,out] aBuilder         The frame builder to append the Link Accept Command to.
         * @param[in]     aFrameTimestamp  The frame SFD-end timestamp in microseconds (used to compute slot offset).
         *
         * @retval kErrorNone         Successfully encoded the Link Accept Command.
         * @retval kErrorInvalidArgs  `mHasSlw` is set but `mListenSchedule` is not specified.
         * @retval kErrorNoBufs       Insufficient space remaining in @p aBuilder.
         */
        Error PrepareIn(FrameBuilder &aBuilder, Radio::Time64 aFrameTimestamp);

        bool           mHasSlw : 1;                 ///< Whether Scheduled Listen Window is present.
        bool           mHasSupervisionInterval : 1; ///< Whether Supervision Interval is present.
        uint8_t        mSupervisionInterval;        ///< Supervision interval when `mHasSupervisionInterval`.
        ListenSchedule mListenSchedule;             ///< Scheduled Listen Window when `mHasSlw`.
    };

private:
    static constexpr uint8_t kFlagSlw                 = (1 << 7);
    static constexpr uint8_t kFlagSupervisionInterval = (1 << 6);
};

/**
 * Defines constants and payload structures for the Thread Direct Link Update Command.
 */
class LinkUpdateCommand : private CommandUtils
{
public:
    /**
     * Represents the Link Update Command payload information.
     *
     * `mHasRam` and `mHasSlw` represent full schedule state (omitting either clears the stored schedule), whereas
     * omitting clock accuracy, supervision interval, or channel leaves the previously communicated value unchanged.
     */
    struct Info : public Clearable<Info>
    {
        /**
         * Validates the Link Update Command `Info`.
         *
         * Checks that `mRadioAvailability` is specified when `mHasRam` is set, that `mListenSchedule` is specified
         * when `mHasSlw` is set, that both are stride-aligned when both are present, and that `mChannel` is a valid
         * radio channel when `mHasChannel` is set.
         *
         * @retval TRUE   The Link Update Command info is valid.
         * @retval FALSE  One or more Link Update Command info fields are invalid.
         */
        bool IsValid(void) const;

        /**
         * Parses the Link Update Command payload from a given `FrameData`.
         *
         * Parses the fields from @p aPayloadData. Slot definition, RAM, and SLW wire constraints are checked during
         * parsing (callers can use `IsValid()` to check remaining field validity, such as `mChannel`).
         *
         * @param[in] aPayloadData     The frame payload data starting at the MAC Command ID.
         * @param[in] aFrameTimestamp  The frame SFD-end timestamp in microseconds (used to compute slot start time).
         *
         * @retval kErrorNone   Successfully parsed the Link Update Command payload.
         * @retval kErrorParse  Failed to parse the command header or a field was truncated or malformed.
         */
        Error ParseFrom(const FrameData &aPayloadData, Radio::Time64 aFrameTimestamp);

        /**
         * Encodes the Link Update Command payload into a `FrameBuilder`.
         *
         * Encodes the header and any present optional fields without calling `IsValid()`. When `mHasRam` or `mHasSlw`
         * is set, the corresponding schedule must be specified and is rebased to @p aFrameTimestamp.
         *
         * @param[in,out] aBuilder         The frame builder to append the Link Update Command to.
         * @param[in]     aFrameTimestamp  The frame SFD-end timestamp in microseconds (used to compute slot offset).
         *
         * @retval kErrorNone         Successfully encoded the Link Update Command.
         * @retval kErrorInvalidArgs  A flagged schedule is not specified, or RAM and SLW are not stride-aligned.
         * @retval kErrorNoBufs       Insufficient space remaining in @p aBuilder.
         */
        Error PrepareIn(FrameBuilder &aBuilder, Radio::Time64 aFrameTimestamp);

        bool                 mHasRam : 1;                 ///< Whether Radio Availability Mask is present.
        bool                 mHasSlw : 1;                 ///< Whether Scheduled Listen Window is present.
        bool                 mHasClockAccuracy : 1;       ///< Whether Clock Accuracy is present.
        bool                 mHasSupervisionInterval : 1; ///< Whether Supervision Interval is present.
        bool                 mHasChannel : 1;             ///< Whether Channel is present.
        uint8_t              mSupervisionInterval;        ///< Supervision interval when `mHasSupervisionInterval`.
        uint8_t              mChannel;                    ///< Channel when `mHasChannel`.
        RadioAvailability    mRadioAvailability;          ///< Radio Availability Mask when `mHasRam`.
        ListenSchedule       mListenSchedule;             ///< Scheduled Listen Window when `mHasSlw`.
        Radio::ClockAccuracy mClockAccuracy;              ///< Clock accuracy and uncertainty when `mHasClockAccuracy`.
    };

private:
    static constexpr uint8_t kFlagRam                 = (1 << 7);
    static constexpr uint8_t kFlagSlw                 = (1 << 6);
    static constexpr uint8_t kFlagClockAccuracy       = (1 << 5);
    static constexpr uint8_t kFlagSupervisionInterval = (1 << 4);
    static constexpr uint8_t kFlagChannel             = (1 << 3);
};

} // namespace ThreadDirect
} // namespace ot

#endif // OT_CONFIG_THREAD_DIRECT_ENABLE

#endif // OT_CORE_THREAD_DIRECT_TD_COMMANDS_HPP_
