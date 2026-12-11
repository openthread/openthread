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

#ifndef OT_NEXUS_PLATFORM_NEXUS_SCHEDULER_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_SCHEDULER_HPP_

#include "openthread-core-config.h"

#include <stddef.h>
#include <stdint.h>
#include <unordered_set>
#include <vector>

namespace ot {
namespace Nexus {

/**
 * Implements a deterministic discrete-event scheduler at 1 microsecond resolution.
 *
 * Events are ordered by `(timestamp, event ID)` so ties at equal timestamps are broken strictly in FIFO insertion
 * order.
 */
class Scheduler
{
public:
    using EventId  = uint64_t;                 ///< Unique identifier assigned to a scheduled event.
    using Callback = void (*)(void *aContext); ///< Callback invoked when a scheduled event fires.

    static constexpr EventId kInvalidEventId = 0; ///< Sentinel representing no scheduled event.

    /**
     * Initializes the scheduler.
     */
    Scheduler(void)
        : mNextId(1)
    {
    }

    /**
     * Schedules a callback to execute at a given timestamp.
     *
     * @param[in] aTimestampUs  The target timestamp in microseconds.
     * @param[in] aCallback     The callback function pointer.
     * @param[in] aContext      An opaque context pointer passed to @p aCallback.
     *
     * @returns The assigned event ID, or `kInvalidEventId` if @p aCallback is `nullptr`.
     */
    EventId ScheduleAt(uint64_t aTimestampUs, Callback aCallback, void *aContext);

    /**
     * Cancels a previously scheduled event.
     *
     * Canceling `kInvalidEventId`, an unknown ID, or an already canceled or dispatched ID is a no-op.
     *
     * @param[in] aId  The event ID to cancel.
     */
    void Cancel(EventId aId);

    /**
     * Removes all pending events and resets the scheduler state.
     */
    void Clear(void);

    /**
     * Gets the timestamp of the earliest non-canceled pending event.
     *
     * @param[out] aTimestampUs  A reference to output the next event timestamp in microseconds.
     *
     * @retval TRUE   A pending event exists and @p aTimestampUs was updated.
     * @retval FALSE  The scheduler has no pending events.
     */
    bool GetNextEventTimeUs(uint64_t &aTimestampUs);

    /**
     * Dispatches the next pending event if its timestamp is at or before @p aMaxTimeUs.
     *
     * Advances @p aNowUs to `Max(aNowUs, eventTimestampUs)` before invoking the event callback.
     *
     * @param[in]     aMaxTimeUs  The inclusive upper bound timestamp in microseconds.
     * @param[in,out] aNowUs      The current simulation time in microseconds.
     *
     * @retval TRUE   An event was dispatched.
     * @retval FALSE  No pending event has a timestamp at or before @p aMaxTimeUs.
     */
    bool DispatchNext(uint64_t aMaxTimeUs, uint64_t &aNowUs);

private:
    static constexpr size_t kMinCompactSize = 64;

    struct ScheduledEvent
    {
        bool operator>(const ScheduledEvent &aOther) const
        {
            return (mTimestampUs != aOther.mTimestampUs) ? (mTimestampUs > aOther.mTimestampUs) : (mId > aOther.mId);
        }

        uint64_t mTimestampUs;
        EventId  mId;
        Callback mCallback;
        void    *mContext;
    };

    void PruneCanceledTop(void);
    void Compact(void);

    EventId                     mNextId;
    std::vector<ScheduledEvent> mHeap;
    std::unordered_set<EventId> mPendingIds;
};

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_SCHEDULER_HPP_
