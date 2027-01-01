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
 *   This file implements the `SubMac` listen scheduler and timed RX helpers.
 */

#include "sub_mac.hpp"

#if OT_CONFIG_MAC_TARGET_TIME_RX_ENABLE

#include "common/code_utils.hpp"
#include "instance/instance.hpp"

namespace ot {
namespace Mac {

RegisterLogModule("SubMac");

//---------------------------------------------------------------------------------------------------------------------
// NextRadioFireTime

SubMac::NextRadioFireTime::NextRadioFireTime(Instance &aInstance)
    : mFireTime(Radio::kMaxTime64)
{
    mNow.SetToNow(aInstance.Get<Radio::Radio>());
}

void SubMac::NextRadioFireTime::ScheduleTimer(TimerMicro &aTimer) const
{
    // Schedule `aTimer` to fire at the radio time `mFireTime`
    // using the synced reference `mNow` to translate radio time to
    // local time.

    uint32_t delay;

    if (mFireTime == Radio::kMaxTime64)
    {
        aTimer.Stop();
        ExitNow();
    }

    delay = (mFireTime <= mNow.GetAsTime64()) ? 0 : ClampToUint32(mFireTime - mNow.GetAsTime64());

    aTimer.StartAt(mNow.GetAsLocalTimeMicro(), delay);

exit:
    return;
}

//---------------------------------------------------------------------------------------------------------------------
// TimedRx

void SubMac::TimedRx::Init(Radio::Time64 aStartTime, uint32_t aDuration, uint8_t aChannel)
{
    mStartTime   = aStartTime;
    mDuration    = aDuration;
    mChannel     = aChannel;
    mIsSpecified = true;
}

#if (OPENTHREAD_FTD || OPENTHREAD_MTD) && OT_CONFIG_THREAD_DIRECT_ENABLE
void SubMac::TimedRx::InitFrom(const ThreadDirect::TimeWindow &aWindow, uint8_t aChannel)
{
    // `aWindow` represents an RX-on (preamble-detection) window. Shift the
    // start by `Radio::kHeaderShrDuration` (keeping the end time unchanged)
    // so `TimedRx` represents the earliest expected end-of-SFD time, then
    // apply `kTimedRxTimeAhead`.

    uint32_t duration = aWindow.GetDuration();

    if (duration <= Radio::kHeaderShrDuration)
    {
        Clear();
    }
    else
    {
        Init(AddSafely<uint64_t>(aWindow.GetStartTime(), Radio::kHeaderShrDuration),
             duration - Radio::kHeaderShrDuration, aChannel);
        ApplyTimeAhead();
    }
}
#endif

void SubMac::TimedRx::ApplyTimeAhead(void)
{
    // Applies `kTimedRxTimeAhead` by shifting `mStartTime` earlier and
    // extending `mDuration` by the same amount (keeping `GetEndTime()`
    // unchanged), clamping to prevent `mStartTime` underflow or
    // `mDuration` overflow.

    uint32_t ahead = static_cast<uint32_t>(Min<Radio::Time64>(kTimedRxTimeAhead, mStartTime));

    ahead = Min(ahead, NumericLimits<uint32_t>::kMax - mDuration);

    mStartTime -= ahead;
    mDuration += ahead;
}

void SubMac::TimedRx::ScheduleOnRadio(Radio::Radio &aRadio) const
{
    Error error = aRadio.ReceiveAt(mChannel, Radio::ConvertTime64To32(mStartTime), mDuration);

    LogWarnOnError(error, "Radio::ReceiveAt()");
}

bool SubMac::TimedRx::operator==(const TimedRx &aOther) const
{
    bool matches = false;

    VerifyOrExit(mIsSpecified && aOther.mIsSpecified);
    matches = (mStartTime == aOther.mStartTime) && (mDuration == aOther.mDuration) && (mChannel == aOther.mChannel);

exit:
    return matches;
}

//---------------------------------------------------------------------------------------------------------------------
// ListenScheduler

SubMac::ListenScheduler::ListenScheduler(Instance &aInstance)
    : InstanceLocator(aInstance)
    , mTimer(aInstance)
{
}

void SubMac::ListenScheduler::Stop(void) { mTimer.Stop(); }

void SubMac::ListenScheduler::Schedule(void)
{
    SchedInfo info(GetInstance());

    VerifyOrExit(Get<SubMac>().IsEnabled());

    // `ScheduleCsl()` must be called before other listen schedulers
    // (`ScheduleTdListener()` and `InitiatorManager::DetermineNextConnWindow()`).
    // It uses `info.Init()` to set the initial window without scheduling a
    // timer for the window's end time, avoiding an extra timer wakeup at
    // the end of each CSL window when only CSL is active.

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE
    ScheduleCsl(info);
#endif

#if (OPENTHREAD_FTD || OPENTHREAD_MTD) && OPENTHREAD_CONFIG_TD_WAKE_LISTENER_ENABLE
    ScheduleTdListener(info);
#endif

#if (OPENTHREAD_FTD || OPENTHREAD_MTD) && OPENTHREAD_CONFIG_TD_WAKE_INITIATOR_ENABLE
    Get<ThreadDirect::InitiatorManager>().DetermineNextConnWindow(info, kTdInitiatorPriority);
#endif

    info.ScheduleNextFireTimeOn(mTimer);

    Get<SubMac>().ReceiveAt(info.GetTimedRx());

exit:
    return;
}

#if OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE

void SubMac::ListenScheduler::ScheduleCsl(SchedInfo &aInfo)
{
    CslReceiver &cslReceiver = Get<SubMac>().mCslReceiver;

    VerifyOrExit(cslReceiver.IsEnabled());

    // Advance the CSL window once within `kCslTransitionToNextAheadTime`
    // of the next window's start time, and set the next timer fire time
    // to that transition point.

    while (cslReceiver.GetNextWindow().GetStartTime() <= aInfo.GetNow().GetAsTime64() + kCslTransitionToNextAheadTime)
    {
        cslReceiver.AdvanceToNextWindow();
    }

    // Use `aInfo.Init()` with the earliest CSL window that has not yet
    // ended (instead of `aInfo.Update()`) so that when only CSL is used,
    // the timer only fires once per period at the transition point
    // rather than also waking up at the end of `GetCurWindow()`.

    aInfo.Init(cslReceiver.GetCurWindow().HasEnded(aInfo.GetNow()) ? cslReceiver.GetNextWindow()
                                                                   : cslReceiver.GetCurWindow(),
               kCslPriority);

    aInfo.UpdateNextFireTime(cslReceiver.GetNextWindow().GetStartTime() - kCslTransitionToNextAheadTime);

exit:
    return;
}

#endif // OPENTHREAD_CONFIG_MAC_CSL_RECEIVER_ENABLE

#if (OPENTHREAD_FTD || OPENTHREAD_MTD) && OPENTHREAD_CONFIG_TD_WAKE_LISTENER_ENABLE

void SubMac::ListenScheduler::ScheduleTdListener(SchedInfo &aInfo)
{
    TimedRx timedRx;

    VerifyOrExit(Get<ThreadDirect::Listener>().IsRunning());
    Get<ThreadDirect::Listener>().DetermineCurWindow(aInfo.GetNow(), timedRx);
    aInfo.Update(timedRx, kTdListenerPriority);

exit:
    return;
}

#endif

//---------------------------------------------------------------------------------------------------------------------
// ListenScheduler::SchedInfo

SubMac::ListenScheduler::SchedInfo::SchedInfo(Instance &aInstance)
    : mNextFireTime(aInstance)
    , mPriority(0)
{
}

void SubMac::ListenScheduler::SchedInfo::Init(const TimedRx &aTimedRx, uint8_t aPriority)
{
    // Initializes `mTimedRx` and `mPriority` directly without updating
    // `mNextFireTime` (unlike `Update()`, which also schedules the timer
    // for the selected window's end time).

    mTimedRx  = aTimedRx;
    mPriority = aPriority;
}

void SubMac::ListenScheduler::SchedInfo::Update(const TimedRx &aTimedRx, uint8_t aPriority)
{
    // Evaluates candidate `aTimedRx` against the current `mTimedRx`
    // to determine:
    // - Which window takes precedence right now. Earlier active or
    //   starting window, breaking ties by higher priority.
    // - When the scheduler timer needs to fire next. Either when the
    //   selected window ends, or earlier if a higher priority window
    //   starts later and may preempt it.

    bool shouldReplace = false;

    VerifyOrExit(aTimedRx.IsSpecified());
    VerifyOrExit(!aTimedRx.HasEnded(GetNow()));

    if (!mTimedRx.IsSpecified() || mTimedRx.HasEnded(GetNow()))
    {
        shouldReplace = true;
    }
    else if ((mTimedRx.HasStarted(GetNow()) && aTimedRx.HasStarted(GetNow())) ||
             (aTimedRx.GetStartTime() == mTimedRx.GetStartTime()))
    {
        shouldReplace = (aPriority > mPriority);
    }
    else if (aTimedRx.GetStartTime() < mTimedRx.GetStartTime())
    {
        shouldReplace = true;

        if (mPriority > aPriority)
        {
            // Previous `mTimedRx` has higher priority and starts
            // later. Schedule timer for when it starts in case it
            // preempts `aTimedRx`.
            UpdateNextFireTime(mTimedRx.GetStartTime());
        }
    }
    else if (aPriority > mPriority)
    {
        // Candidate `aTimedRx` has higher priority and starts later.
        // Schedule timer for when it starts in case it preempts
        // `mTimedRx`.
        UpdateNextFireTime(aTimedRx.GetStartTime());
    }

    if (shouldReplace)
    {
        mTimedRx  = aTimedRx;
        mPriority = aPriority;
    }

    UpdateNextFireTime(mTimedRx.GetEndTime());

exit:
    return;
}

} // namespace Mac
} // namespace ot

#endif // OT_CONFIG_MAC_TARGET_TIME_RX_ENABLE
