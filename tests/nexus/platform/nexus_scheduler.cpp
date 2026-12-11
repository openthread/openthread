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

#include "nexus_scheduler.hpp"

#include <algorithm>
#include <functional>

#include "common/code_utils.hpp"
#include "common/num_utils.hpp"

namespace ot {
namespace Nexus {

Scheduler::EventId Scheduler::ScheduleAt(uint64_t aTimestampUs, Callback aCallback, void *aContext)
{
    EventId        id = kInvalidEventId;
    ScheduledEvent event;

    VerifyOrExit(aCallback != nullptr);

    id = mNextId++;

    event.mTimestampUs = aTimestampUs;
    event.mId          = id;
    event.mCallback    = aCallback;
    event.mContext     = aContext;

    mHeap.push_back(event);
    std::push_heap(mHeap.begin(), mHeap.end(), std::greater<ScheduledEvent>());
    mPendingIds.insert(id);

exit:
    return id;
}

void Scheduler::Cancel(EventId aId)
{
    VerifyOrExit(aId != kInvalidEventId);
    VerifyOrExit(mPendingIds.erase(aId) > 0);

    if (mPendingIds.empty())
    {
        mHeap.clear();
    }
    else if ((mHeap.size() >= kMinCompactSize) && (mHeap.size() > (mPendingIds.size() * 2)))
    {
        Compact();
    }

exit:
    return;
}

void Scheduler::Clear(void)
{
    mHeap.clear();
    mPendingIds.clear();
    mNextId = 1;
}

void Scheduler::PruneCanceledTop(void)
{
    while (!mHeap.empty() && (mPendingIds.find(mHeap.front().mId) == mPendingIds.end()))
    {
        std::pop_heap(mHeap.begin(), mHeap.end(), std::greater<ScheduledEvent>());
        mHeap.pop_back();
    }
}

void Scheduler::Compact(void)
{
    size_t writeIndex = 0;

    for (size_t readIndex = 0; readIndex < mHeap.size(); readIndex++)
    {
        if (mPendingIds.find(mHeap[readIndex].mId) != mPendingIds.end())
        {
            if (writeIndex != readIndex)
            {
                mHeap[writeIndex] = mHeap[readIndex];
            }

            writeIndex++;
        }
    }

    mHeap.resize(writeIndex);
    std::make_heap(mHeap.begin(), mHeap.end(), std::greater<ScheduledEvent>());
}

bool Scheduler::GetNextEventTimeUs(uint64_t &aTimestampUs)
{
    bool hasEvent = false;

    PruneCanceledTop();
    VerifyOrExit(!mHeap.empty());

    aTimestampUs = mHeap.front().mTimestampUs;
    hasEvent     = true;

exit:
    return hasEvent;
}

bool Scheduler::DispatchNext(uint64_t aMaxTimeUs, uint64_t &aNowUs)
{
    bool           dispatched = false;
    ScheduledEvent event;

    PruneCanceledTop();
    VerifyOrExit(!mHeap.empty());
    VerifyOrExit(mHeap.front().mTimestampUs <= aMaxTimeUs);

    std::pop_heap(mHeap.begin(), mHeap.end(), std::greater<ScheduledEvent>());
    event = mHeap.back();
    mHeap.pop_back();
    mPendingIds.erase(event.mId);

    if (mPendingIds.empty())
    {
        mHeap.clear();
    }

    aNowUs = Max(aNowUs, event.mTimestampUs);
    event.mCallback(event.mContext);
    dispatched = true;

exit:
    return dispatched;
}

} // namespace Nexus
} // namespace ot
