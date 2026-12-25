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
 *   This file includes definitions for Thread Direct Wake Initiator.
 */

#ifndef OT_CORE_THREAD_DIRECT_TD_INITIATOR_HPP_
#define OT_CORE_THREAD_DIRECT_TD_INITIATOR_HPP_

#include "openthread-core-config.h"

#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE

#include <openthread/thread_direct_initiator.h>

#include "common/as_core_type.hpp"
#include "common/callback.hpp"
#include "common/clearable.hpp"
#include "common/error.hpp"
#include "common/heap_allocatable.hpp"
#include "common/linked_list.hpp"
#include "common/locator.hpp"
#include "common/non_copyable.hpp"
#include "common/num_utils.hpp"
#include "common/pool.hpp"
#include "common/time.hpp"
#include "common/timer.hpp"
#include "mac/mac_types.hpp"
#include "mac/sub_mac.hpp"
#include "radio/radio.hpp"
#include "radio/radio_types.hpp"
#include "thread_direct/td_types.hpp"

//----------------------------------------------------------------------------------------------------------------------

struct otThreadDirectInitiator
{
};

namespace ot {
namespace ThreadDirect {

class InitiatorManager;
class KeyManager;
class UnitTester;

/**
 * Implements a Thread Direct Wake Initiator session.
 */
class Initiator : public otThreadDirectInitiator,
                  public InstanceLocatorInit,
                  public LinkedListEntry<Initiator>,
#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_USE_HEAP_ENABLE
                  public Heap::Allocatable<Initiator>,
#endif
                  private NonCopyable
{
    friend class InitiatorManager;
    friend class LinkedList<Initiator>;
    friend class LinkedListEntry<Initiator>;
    friend class KeyManager;
    friend class UnitTester;

public:
    /**
     * Pointer to a callback function invoked when an `Initiator` finishes.
     */
    typedef otThreadDirectInitiatorDoneCallback DoneCallback;

    /**
     * Pointer to a callback function invoked when a valid Thread Direct Link Request frame is received.
     */
    typedef otThreadDirectInitiatorRequestCallback RequestCallback;

    /**
     * Represents information about a received Thread Direct Link Request frame.
     */
    typedef otThreadDirectInitiatorRequestInfo RequestInfo;

    /**
     * Represents the configuration parameters for starting an `Initiator`.
     */
    class Config : public otThreadDirectInitiatorConfig, public Clearable<Config>
    {
    public:
        static constexpr uint8_t  kMinRetryInterval     = 1;                            ///< Min retry interval.
        static constexpr uint8_t  kMaxRetryInterval     = 16;                           ///< Max retry interval.
        static constexpr uint8_t  kMaxRetryCount        = 15;                           ///< Max retry count.
        static constexpr uint32_t kMaxInterval          = 600 * Time::kOneSecondInUsec; ///< Max interval (usec).
        static constexpr uint64_t kMaxFutureStartOffset = 600 * Time::kOneSecondInUsec; ///< Max future start (usec).

        /**
         * Gets the effective Wake radio channel (returning the default Wake channel if `mWakeChannel` is `0`).
         *
         * @returns The effective Wake radio channel.
         */
        uint8_t GetWakeChannel(void) const { return (mWakeChannel == 0) ? kDefaultChannel : mWakeChannel; }

        /**
         * Gets the effective Link radio channel for Connection Windows (returning `GetWakeChannel()` if
         * `mLinkChannel` is `0`).
         *
         * @returns The effective Link radio channel.
         */
        uint8_t GetLinkChannel(void) const { return (mLinkChannel == 0) ? GetWakeChannel() : mLinkChannel; }

        /**
         * Gets the effective Wake Interval in microseconds (returning the default interval if `mWakeInterval` is `0`).
         *
         * @returns The effective Wake Interval in microseconds.
         */
        uint32_t GetWakeInterval(void) const { return (mWakeInterval == 0) ? kDefaultInterval : mWakeInterval; }

        /**
         * Gets the effective Wake Duration in microseconds (returning the default duration if `mWakeDuration` is `0`).
         *
         * @returns The effective Wake Duration in microseconds.
         */
        uint32_t GetWakeDuration(void) const { return (mWakeDuration == 0) ? kDefaultDuration : mWakeDuration; }

        /**
         * Gets the effective Rendezvous Time in units of 625 microseconds (returning the default Rendezvous Time if
         * `mRendezvousTime` is `0`).
         *
         * @returns The effective Rendezvous Time.
         */
        uint8_t GetRendezvousTime(void) const
        {
            return (mRendezvousTime == 0) ? kDefaultRendezvousTime : mRendezvousTime;
        }

        /**
         * Gets the effective Retry Interval in units of 2.5 ms (returning the default Retry Interval if
         * `mHasConnParams` is `false` or `mRetryInterval` is `0`).
         *
         * @returns The effective Retry Interval.
         */
        uint8_t GetRetryInterval(void) const
        {
            return (!mHasConnParams || (mRetryInterval == 0)) ? kDefaultRetryInterval : mRetryInterval;
        }

        /**
         * Gets the effective Retry Count (returning the default Retry Count if `mHasConnParams` is `false`).
         *
         * @returns The effective Retry Count.
         */
        uint8_t GetRetryCount(void) const { return mHasConnParams ? mRetryCount : kDefaultRetryCount; }

        /**
         * Determines the initial Wake transmission start time relative to @p aNow.
         *
         * Returns @p aNow plus a short default start delay if `mStartTime` is `0`, `mStartTime` if it is in the
         * future, or `mStartTime` adjusted forward by multiples of the Wake Interval to the upcoming transmission
         * time at or after @p aNow.
         *
         * @param[in] aNow  The current radio time (microseconds).
         *
         * @returns The initial Wake transmission start time (microseconds).
         */
        Radio::Time64 DetermineStartTime(Radio::Time64 aNow) const;

        /**
         * Indicates whether the configuration parameters are valid at @p aNow.
         *
         * Checks that `mKey` is non-null, the effective Wake and Link channels are valid, the Wake Interval does not
         * exceed `kMaxInterval`, Connection Parameters (when `mHasConnParams` is `true`) are within valid range, and
         * any future `mStartTime` (`> aNow`) does not exceed `aNow + kMaxFutureStartOffset`.
         *
         * @param[in] aNow  The current radio time (microseconds).
         *
         * @retval TRUE   The configuration parameters are valid.
         * @retval FALSE  The configuration parameters are invalid.
         */
        bool IsValid(Radio::Time64 aNow) const;

    private:
        static constexpr uint8_t  kDefaultChannel        = OT_THREAD_DIRECT_INITIATOR_CHANNEL;
        static constexpr uint32_t kDefaultInterval       = OT_THREAD_DIRECT_INITIATOR_INTERVAL;
        static constexpr uint32_t kDefaultDuration       = OT_THREAD_DIRECT_INITIATOR_DURATION;
        static constexpr uint8_t  kDefaultRendezvousTime = OT_THREAD_DIRECT_INITIATOR_RENDEZVOUS_TIME;
        static constexpr uint8_t  kDefaultRetryInterval  = OT_THREAD_DIRECT_INITIATOR_RETRY_INTERVAL;
        static constexpr uint8_t  kDefaultRetryCount     = OT_THREAD_DIRECT_INITIATOR_RETRY_COUNT;
        static constexpr uint32_t kDefaultStartDelay     = 2000;
    };

    /**
     * Stops and frees this `Initiator`.
     */
    void Stop(void);

    /**
     * Gets the information for the most recently received Thread Direct Link Request frame.
     *
     * @param[out] aRequestInfo  A reference to a `RequestInfo` structure to populate.
     *
     * @retval kErrorNone      Successfully retrieved the Link Request information in @p aRequestInfo.
     * @retval kErrorNotFound  No valid Link Request information is available.
     */
    Error GetRequestInfo(RequestInfo &aRequestInfo) const;

private:
    static constexpr uint32_t kRendezvousTimeUnit    = SlotGrid::kSlotDuration;
    static constexpr uint32_t kRetryIntervalUnit     = 2500; // in usec
    static constexpr uint32_t kConnWindowDuration    = 3000; // in usec
    static constexpr uint32_t kConnWindowEndMargin   = 1000; // in usec
    static constexpr uint32_t kCompletionGracePeriod = 40 * Time::kOneMsecInUsec;

    using SchedInfo = Mac::SubMac::TxScheduler::SchedInfo;
    using TxRequest = Mac::SubMac::ScheduledTransmitter::Request;
    using TimedRx   = Mac::SubMac::TimedRx;

    enum ConnWindowSearchMode : uint8_t
    {
        kNextConnWindowAtOrAfter,
        kPrevConnWindowAtOrBefore,
    };

    // Preliminary storage for the most recently received Link Request.
    // Additional fields (such as connection window timing, frame counter,
    // and parsed command parameters) will be added with link establishment.
    struct RxRequest : public Clearable<RxRequest>
    {
        bool            mIsValid : 1;
        Radio::Time64   mRxTimestamp;
        Mac::ExtAddress mExtAddress;
    };

    void          Init(Instance &aInstance, const Config &aConfig, Radio::Time64 aNow);
    bool          Matches(const Key &aKey) const { return mKey == &aKey; }
    bool          Matches(Radio::Time64 aNow) const { return mExpireTime <= aNow; }
    uint32_t      DetermineRendezvousTimeInUsec(void) const;
    uint32_t      DetermineRetryIntervalInUsec(void) const;
    uint8_t       DetermineLinkChannel(void) const;
    uint32_t      DetermineMaxWakeCount(void) const;
    Radio::Time64 DetermineExpireTime(void) const;
    Error         DetermineConnWindow(ConnWindowSearchMode aMode, Radio::Time64 aTime, TimedRx &aTimedRx) const;
    void          DetermineNextTx(SchedInfo &aSchedInfo);
    static Error  PrepareWakeFrame(Radio::Time64 aTxTime, Mac::TxFrame &aFrame, void *aContext);
    static void   HandleWakeTxDone(Mac::TxFrame &aTxFrame, Mac::RxFrame *aAckFrame, Error aError, void *aContext);
    Error         PrepareWakeFrame(Radio::Time64 aTxTime, Mac::TxFrame &aFrame);
    void          HandleWakeTxDone(Mac::TxFrame &aTxFrame, Mac::RxFrame *aAckFrame, Error aError);
    bool          ProcessRxFrame(Mac::RxFrame::ParseInfo &aFrameInfo, const KeyId &aKeyId);

    Initiator                *mNext;
    Key                      *mKey;
    Callback<DoneCallback>    mDoneCallback;
    Callback<RequestCallback> mRequestCallback;
    Radio::Time64             mWakeStartTime;
    Radio::Time64             mNextWakeTxTime;
    Radio::Time64             mExpireTime;
    Mac::ExtAddress           mDstExtAddress;
    uint32_t                  mWakeInterval;
    uint32_t                  mWakeDuration;
    uint32_t                  mFirstWakeFrameCounter;
    uint32_t                  mLastWakeFrameCounter;
    uint8_t                   mWakeChannel;
    uint8_t                   mLinkChannel;
    uint8_t                   mRendezvousTime;
    uint8_t                   mRetryInterval;
    uint8_t                   mRetryCount;
    bool                      mIsUnicast : 1;
    bool                      mIncludePanId : 1;
    bool                      mHasConnParams : 1;
    RxRequest                 mRxRequest;
};

/**
 * Manages active Thread Direct Wake Initiator sessions.
 */
class InitiatorManager : public InstanceLocator, private NonCopyable
{
    friend class ot::Instance;
    friend class ot::Mac::SubMac;
    friend class Initiator;
    friend class KeyManager;
    friend class UnitTester;

public:
    /**
     * Represents the linked list of active Thread Direct Wake Initiators.
     */
    typedef LinkedList<Initiator> InitiatorList;

    /**
     * Represents an iterator for iterating through active `Initiator` instances.
     */
    class Iterator : public otThreadDirectInitiatorIterator
    {
    public:
        /**
         * Initializes the `Iterator` to iterate over active `Initiator` instances.
         *
         * @param[in] aInstance  A reference to the OpenThread instance.
         */
        void Init(Instance &aInstance);

        /**
         * Gets the next active `Initiator` in the list and advances the iterator.
         *
         * @returns A pointer to the next active `Initiator`, or `nullptr` if the end of the list is reached.
         */
        Initiator *GetNext(void);
    };

    /**
     * Initializes the `InitiatorManager` object.
     *
     * @param[in] aInstance  A reference to the OpenThread instance.
     */
    explicit InitiatorManager(Instance &aInstance);

#if OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_USE_HEAP_ENABLE
    /**
     * Destroys the `InitiatorManager` object and frees any heap-allocated `Initiator` entries.
     */
    ~InitiatorManager(void);
#endif

    /**
     * Creates and starts a new Thread Direct Wake Initiator with the given configuration.
     *
     * @param[in] aConfig  The initiator configuration.
     *
     * @returns A pointer to the newly created `Initiator`, or `nullptr` if it could not be created or started.
     */
    Initiator *Start(const Initiator::Config &aConfig);

    /**
     * Immediately stops and frees an active `Initiator`.
     *
     * @param[in] aInitiator  The active `Initiator` to stop and free.
     */
    void Stop(Initiator &aInitiator);

    /**
     * Gets the list of active Thread Direct Wake Initiators.
     *
     * @returns A constant reference to the `InitiatorList`.
     */
    const InitiatorList &GetInitiatorList(void) const { return mInitiators; }

    /**
     * Gets the list of active Thread Direct Wake Initiators.
     *
     * @returns A reference to the `InitiatorList`.
     */
    InitiatorList &GetInitiatorList(void) { return mInitiators; }

private:
    static constexpr uint16_t kMaxInitiators = OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_MAX_CONCURRENT;

    using TxSchedInfo     = Mac::SubMac::TxScheduler::SchedInfo;
    using ListenSchedInfo = Mac::SubMac::ListenScheduler::SchedInfo;

    Initiator *AllocateInitiator(void);
    void       FreeInitiator(Initiator &aInitiator);
    void       HandleKeyUnregistered(Key &aKey);
    void       DetermineNextTx(TxSchedInfo &aSchedInfo);
    void       DetermineNextConnWindow(ListenSchedInfo &aSchedInfo, uint8_t aPriority);
    bool       ProcessRxFrame(Mac::RxFrame::ParseInfo &aFrameInfo);
    void       UpdateTimer(void);
    void       HandleTimer(void);

    using ExpireTimer = TimerMilliIn<InitiatorManager, &InitiatorManager::HandleTimer>;

    LinkedList<Initiator> mInitiators;
    ExpireTimer           mTimer;
#if !OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_USE_HEAP_ENABLE
    Pool<Initiator, kMaxInitiators> mPool;
#endif
};

} // namespace ThreadDirect

DefineCoreType(otThreadDirectInitiator, ThreadDirect::Initiator);
DefineCoreType(otThreadDirectInitiatorConfig, ThreadDirect::Initiator::Config);
DefineCoreType(otThreadDirectInitiatorIterator, ThreadDirect::InitiatorManager::Iterator);

} // namespace ot

#endif // OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE

#endif // OT_CORE_THREAD_DIRECT_TD_INITIATOR_HPP_
