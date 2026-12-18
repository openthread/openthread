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

#include <cmath>
#include <stdio.h>
#include <string.h>

#include <openthread/platform/alarm-micro.h>
#include <openthread/platform/alarm-milli.h>
#include <openthread/platform/time.h>

#include "common/numeric_limits.hpp"
#if OPENTHREAD_CONFIG_TCP_ENABLE
#include "net/tcp6.hpp"
#endif
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "platform/nexus_scheduler.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormTime           = 13 * 1000;
static constexpr uint32_t kAttachAsChildTime  = 5 * 1000;
static constexpr uint32_t kAttachToRouterTime = 200 * 1000;
static constexpr uint32_t kSedPollPeriod      = 200;

struct EventLog
{
    static constexpr uint16_t kMaxEntries = 32;

    void Clear(void) { mCount = 0; }

    void Record(uint32_t aTag, uint64_t aNowUs)
    {
        VerifyOrQuit(mCount < kMaxEntries);
        mTags[mCount]       = aTag;
        mTimestamps[mCount] = aNowUs;
        mCount++;
    }

    uint32_t mTags[kMaxEntries];
    uint64_t mTimestamps[kMaxEntries];
    uint16_t mCount;
};

struct SchedulerEventContext
{
    EventLog *mLog;
    uint64_t *mNowUs;
    uint32_t  mTag;
};

static void HandleLoggedEvent(void *aContext)
{
    SchedulerEventContext *context = static_cast<SchedulerEventContext *>(aContext);

    context->mLog->Record(context->mTag, *context->mNowUs);
}

struct RescheduleContext
{
    Scheduler             *mScheduler;
    EventLog              *mLog;
    uint64_t              *mNowUs;
    Scheduler::EventId     mCancelId;
    SchedulerEventContext *mSameTimeEvent;
    SchedulerEventContext *mEarlierEvent;
};

static void HandleRescheduleEvent(void *aContext)
{
    RescheduleContext *context = static_cast<RescheduleContext *>(aContext);

    context->mLog->Record(10, *context->mNowUs);
    context->mScheduler->Cancel(context->mCancelId);
    VerifyOrQuit(context->mScheduler->ScheduleAt(150, HandleLoggedEvent, context->mEarlierEvent) !=
                 Scheduler::kInvalidEventId);
    VerifyOrQuit(context->mScheduler->ScheduleAt(100, HandleLoggedEvent, context->mSameTimeEvent) !=
                 Scheduler::kInvalidEventId);
}

struct TimerRecordContext
{
    EventLog *mLog;
    uint32_t  mTag;
};

class TestTimerMicro : public TimerMicro
{
public:
    TestTimerMicro(Instance &aInstance, Handler aHandler, void *aContext)
        : TimerMicro(aInstance, aHandler)
        , mContext(aContext)
    {
    }

    void *GetContext(void) { return mContext; }

private:
    void *mContext;
};

static void HandleCoreLoggedEvent(void *aContext)
{
    TimerRecordContext *context = static_cast<TimerRecordContext *>(aContext);

    context->mLog->Record(context->mTag, Core::Get().GetNowMicro64());
}

static void HandleMilliTimer(Timer &aTimer)
{
    TimerRecordContext *context =
        static_cast<TimerRecordContext *>(static_cast<TimerMilliContext &>(aTimer).GetContext());

    context->mLog->Record(context->mTag, Core::Get().GetNowMicro64());
}

static void HandleMicroTimer(Timer &aTimer)
{
    TimerRecordContext *context = static_cast<TimerRecordContext *>(static_cast<TestTimerMicro &>(aTimer).GetContext());

    context->mLog->Record(context->mTag, Core::Get().GetNowMicro64());
}

static void HandleTasklet(Tasklet &aTasklet)
{
    TimerRecordContext *context =
        static_cast<TimerRecordContext *>(static_cast<TaskletContext &>(aTasklet).GetContext());

    context->mLog->Record(context->mTag, Core::Get().GetNowMicro64());
}

struct SubMsAlarmContext
{
    EventLog          *mLog;
    TimerMilliContext *mImmediateTimer;
    TimerMilliContext *mNextMsTimer;
};

static void HandleSubMsMicroTimer(Timer &aTimer)
{
    SubMsAlarmContext *context = static_cast<SubMsAlarmContext *>(static_cast<TestTimerMicro &>(aTimer).GetContext());

    context->mLog->Record(100, Core::Get().GetNowMicro64());
    context->mImmediateTimer->Start(0);
    context->mNextMsTimer->Start(1);
}

struct RssiSampleContext
{
    RadioModel *mModel;
    const Node *mTxNode;
    const Node *mRxNode;
    int16_t    *mSamples;
    uint64_t   *mTimestamps;
    uint32_t    mMaxSamples;
    uint32_t    mCount;
};

static void HandleRssiSampleEvent(void *aContext)
{
    RssiSampleContext *context = static_cast<RssiSampleContext *>(aContext);

    VerifyOrQuit(context->mCount < context->mMaxSamples);
    context->mTimestamps[context->mCount] = Core::Get().GetNowMicro64();
    context->mSamples[context->mCount]    = context->mModel->ComputeRssi(*context->mTxNode, *context->mRxNode);
    context->mCount++;
}

static void TestSchedulerBasicOrderingAndFifo(void)
{
    Scheduler             scheduler;
    EventLog              log;
    uint64_t              nowUs  = 0;
    uint64_t              nextUs = 0;
    SchedulerEventContext ctx[6];

    log.Clear();

    VerifyOrQuit(!scheduler.GetNextEventTimeUs(nextUs));
    VerifyOrQuit(!scheduler.DispatchNext(1000, nowUs));
    VerifyOrQuit(nowUs == 0);
    VerifyOrQuit(scheduler.ScheduleAt(100, nullptr, nullptr) == Scheduler::kInvalidEventId);
    VerifyOrQuit(!scheduler.GetNextEventTimeUs(nextUs));

    for (uint32_t i = 0; i < 6; i++)
    {
        ctx[i].mLog   = &log;
        ctx[i].mNowUs = &nowUs;
        ctx[i].mTag   = i + 1;
    }

    VerifyOrQuit(scheduler.ScheduleAt(300, HandleLoggedEvent, &ctx[0]) != Scheduler::kInvalidEventId);
    VerifyOrQuit(scheduler.ScheduleAt(100, HandleLoggedEvent, &ctx[1]) != Scheduler::kInvalidEventId);
    VerifyOrQuit(scheduler.ScheduleAt(200, HandleLoggedEvent, &ctx[2]) != Scheduler::kInvalidEventId);
    VerifyOrQuit(scheduler.ScheduleAt(100, HandleLoggedEvent, &ctx[3]) != Scheduler::kInvalidEventId);
    VerifyOrQuit(scheduler.ScheduleAt(200, HandleLoggedEvent, &ctx[4]) != Scheduler::kInvalidEventId);
    VerifyOrQuit(scheduler.ScheduleAt(100, HandleLoggedEvent, &ctx[5]) != Scheduler::kInvalidEventId);

    VerifyOrQuit(scheduler.GetNextEventTimeUs(nextUs));
    VerifyOrQuit(nextUs == 100);

    VerifyOrQuit(!scheduler.DispatchNext(50, nowUs));
    VerifyOrQuit(nowUs == 0);
    VerifyOrQuit(log.mCount == 0);

    VerifyOrQuit(scheduler.DispatchNext(100, nowUs));
    VerifyOrQuit(scheduler.DispatchNext(100, nowUs));
    VerifyOrQuit(scheduler.DispatchNext(100, nowUs));
    VerifyOrQuit(!scheduler.DispatchNext(100, nowUs));
    VerifyOrQuit(nowUs == 100);

    VerifyOrQuit(scheduler.GetNextEventTimeUs(nextUs));
    VerifyOrQuit(nextUs == 200);

    while (scheduler.DispatchNext(500, nowUs))
    {
    }

    VerifyOrQuit(!scheduler.GetNextEventTimeUs(nextUs));
    VerifyOrQuit(nowUs == 300);
    VerifyOrQuit(log.mCount == 6);

    VerifyOrQuit((log.mTags[0] == 2) && (log.mTimestamps[0] == 100));
    VerifyOrQuit((log.mTags[1] == 4) && (log.mTimestamps[1] == 100));
    VerifyOrQuit((log.mTags[2] == 6) && (log.mTimestamps[2] == 100));
    VerifyOrQuit((log.mTags[3] == 3) && (log.mTimestamps[3] == 200));
    VerifyOrQuit((log.mTags[4] == 5) && (log.mTimestamps[4] == 200));
    VerifyOrQuit((log.mTags[5] == 1) && (log.mTimestamps[5] == 300));
}

static void TestSchedulerCancelAndClear(void)
{
    Scheduler             scheduler;
    EventLog              log;
    uint64_t              nowUs  = 0;
    uint64_t              nextUs = 0;
    SchedulerEventContext ctx[5];
    Scheduler::EventId    ids[5];

    log.Clear();

    scheduler.Cancel(Scheduler::kInvalidEventId);
    scheduler.Cancel(1);
    scheduler.Cancel(999);

    for (uint32_t i = 0; i < 5; i++)
    {
        ctx[i].mLog   = &log;
        ctx[i].mNowUs = &nowUs;
        ctx[i].mTag   = i + 1;
    }

    ids[0] = scheduler.ScheduleAt(100, HandleLoggedEvent, &ctx[0]);
    ids[1] = scheduler.ScheduleAt(200, HandleLoggedEvent, &ctx[1]);
    ids[2] = scheduler.ScheduleAt(200, HandleLoggedEvent, &ctx[2]);
    ids[3] = scheduler.ScheduleAt(300, HandleLoggedEvent, &ctx[3]);
    ids[4] = scheduler.ScheduleAt(400, HandleLoggedEvent, &ctx[4]);

    scheduler.Cancel(ids[0]);
    scheduler.Cancel(ids[0]);
    scheduler.Cancel(ids[1]);
    scheduler.Cancel(ids[1]);
    scheduler.Cancel(Scheduler::kInvalidEventId);
    scheduler.Cancel(9999);

    VerifyOrQuit(scheduler.GetNextEventTimeUs(nextUs));
    VerifyOrQuit(nextUs == 200);

    VerifyOrQuit(scheduler.DispatchNext(250, nowUs));
    VerifyOrQuit(nowUs == 200);
    VerifyOrQuit(log.mCount == 1);
    VerifyOrQuit((log.mTags[0] == 3) && (log.mTimestamps[0] == 200));

    scheduler.Cancel(ids[2]);

    while (scheduler.DispatchNext(500, nowUs))
    {
    }

    VerifyOrQuit(!scheduler.GetNextEventTimeUs(nextUs));
    VerifyOrQuit(nowUs == 400);
    VerifyOrQuit(log.mCount == 3);
    VerifyOrQuit((log.mTags[1] == 4) && (log.mTimestamps[1] == 300));
    VerifyOrQuit((log.mTags[2] == 5) && (log.mTimestamps[2] == 400));

    log.Clear();
    nowUs = 0;

    ids[0] = scheduler.ScheduleAt(100, HandleLoggedEvent, &ctx[0]);
    ids[1] = scheduler.ScheduleAt(200, HandleLoggedEvent, &ctx[1]);
    scheduler.Cancel(ids[0]);
    scheduler.Clear();

    VerifyOrQuit(!scheduler.GetNextEventTimeUs(nextUs));
    VerifyOrQuit(!scheduler.DispatchNext(1000, nowUs));
    VerifyOrQuit(log.mCount == 0);

    VerifyOrQuit(scheduler.ScheduleAt(50, HandleLoggedEvent, &ctx[4]) != Scheduler::kInvalidEventId);
    VerifyOrQuit(scheduler.DispatchNext(100, nowUs));
    VerifyOrQuit(!scheduler.GetNextEventTimeUs(nextUs));
    VerifyOrQuit(nowUs == 50);
    VerifyOrQuit((log.mCount == 1) && (log.mTags[0] == 5) && (log.mTimestamps[0] == 50));

    log.Clear();
    nowUs = 0;

    {
        Scheduler::EventId liveA = scheduler.ScheduleAt(1000000, HandleLoggedEvent, &ctx[0]);
        Scheduler::EventId liveB = scheduler.ScheduleAt(2000000, HandleLoggedEvent, &ctx[1]);

        VerifyOrQuit((liveA != Scheduler::kInvalidEventId) && (liveB != Scheduler::kInvalidEventId));

        for (uint32_t i = 0; i < 200; i++)
        {
            Scheduler::EventId tempId = scheduler.ScheduleAt(500000 + i, HandleLoggedEvent, &ctx[2]);

            VerifyOrQuit(tempId != Scheduler::kInvalidEventId);
            scheduler.Cancel(tempId);
        }

        VerifyOrQuit(scheduler.GetNextEventTimeUs(nextUs));
        VerifyOrQuit(nextUs == 1000000);

        VerifyOrQuit(scheduler.DispatchNext(1000000, nowUs));
        VerifyOrQuit((log.mCount == 1) && (log.mTags[0] == 1) && (log.mTimestamps[0] == 1000000));

        scheduler.Cancel(liveA);
        VerifyOrQuit(scheduler.GetNextEventTimeUs(nextUs));
        VerifyOrQuit(nextUs == 2000000);

        VerifyOrQuit(scheduler.DispatchNext(2000000, nowUs));
        VerifyOrQuit(!scheduler.GetNextEventTimeUs(nextUs));
        VerifyOrQuit((log.mCount == 2) && (log.mTags[1] == 2) && (log.mTimestamps[1] == 2000000));
    }
}

static void TestSchedulerRescheduleAndPastTimestamp(void)
{
    Scheduler             scheduler;
    EventLog              log;
    uint64_t              nowUs = 0;
    SchedulerEventContext sameTimeCtx{&log, &nowUs, 11};
    SchedulerEventContext earlierCtx{&log, &nowUs, 12};
    SchedulerEventContext canceledCtx{&log, &nowUs, 13};
    SchedulerEventContext laterCtx{&log, &nowUs, 14};
    RescheduleContext     reschedCtx;

    log.Clear();

    reschedCtx.mScheduler     = &scheduler;
    reschedCtx.mLog           = &log;
    reschedCtx.mNowUs         = &nowUs;
    reschedCtx.mSameTimeEvent = &sameTimeCtx;
    reschedCtx.mEarlierEvent  = &earlierCtx;
    reschedCtx.mCancelId      = scheduler.ScheduleAt(180, HandleLoggedEvent, &canceledCtx);

    VerifyOrQuit(scheduler.ScheduleAt(200, HandleLoggedEvent, &laterCtx) != Scheduler::kInvalidEventId);
    VerifyOrQuit(scheduler.ScheduleAt(100, HandleRescheduleEvent, &reschedCtx) != Scheduler::kInvalidEventId);

    while (scheduler.DispatchNext(300, nowUs))
    {
    }

    VerifyOrQuit(log.mCount == 4);
    VerifyOrQuit((log.mTags[0] == 10) && (log.mTimestamps[0] == 100));
    VerifyOrQuit((log.mTags[1] == 11) && (log.mTimestamps[1] == 100));
    VerifyOrQuit((log.mTags[2] == 12) && (log.mTimestamps[2] == 150));
    VerifyOrQuit((log.mTags[3] == 14) && (log.mTimestamps[3] == 200));

    log.Clear();
    nowUs = 500;

    {
        SchedulerEventContext past1{&log, &nowUs, 21};
        SchedulerEventContext past2{&log, &nowUs, 22};

        VerifyOrQuit(scheduler.ScheduleAt(300, HandleLoggedEvent, &past2) != Scheduler::kInvalidEventId);
        VerifyOrQuit(scheduler.ScheduleAt(200, HandleLoggedEvent, &past1) != Scheduler::kInvalidEventId);

        while (scheduler.DispatchNext(500, nowUs))
        {
        }

        VerifyOrQuit(nowUs == 500);
        VerifyOrQuit(log.mCount == 2);
        VerifyOrQuit((log.mTags[0] == 21) && (log.mTimestamps[0] == 500));
        VerifyOrQuit((log.mTags[1] == 22) && (log.mTimestamps[1] == 500));
    }
}

static void TestAlarmsAndResets(void)
{
    Core     nexus;
    EventLog log;
    uint64_t baseUs;
    uint64_t nextUs = 0;

    Log("---------------------------------------------------------------------------------------");
    Log("TestAlarmsAndResets");

    {
        Node &node0 = nexus.CreateNode();
        Node &node1 = nexus.CreateNode();

        nexus.AdvanceTime(10);
        baseUs = nexus.GetNowMicro64();

        {
            TimerRecordContext ctxMilli0{&log, 1};
            TimerRecordContext ctxMilli1{&log, 2};
            TimerRecordContext ctxMicro0{&log, 3};
            TimerRecordContext ctxMicro1a{&log, 4};
            TimerRecordContext ctxMicro1b{&log, 5};
            TimerRecordContext ctxStoppedMilli{&log, 6};
            TimerRecordContext ctxStoppedMicro{&log, 7};

            TimerMilliContext timerMilli0(node0.GetInstance(), HandleMilliTimer, &ctxMilli0);
            TimerMilliContext timerMilli1(node1.GetInstance(), HandleMilliTimer, &ctxMilli1);
            TestTimerMicro    timerMicro0(node0.GetInstance(), HandleMicroTimer, &ctxMicro0);
            TestTimerMicro    timerMicro1a(node1.GetInstance(), HandleMicroTimer, &ctxMicro1a);
            TestTimerMicro    timerMicro1b(node1.GetInstance(), HandleMicroTimer, &ctxMicro1b);
            TimerMilliContext timerStoppedMilli(node0.GetInstance(), HandleMilliTimer, &ctxStoppedMilli);
            TestTimerMicro    timerStoppedMicro(node1.GetInstance(), HandleMicroTimer, &ctxStoppedMicro);

            log.Clear();

            timerMilli1.Start(3);
            timerMicro0.Start(2200);
            timerMicro1b.Start(1500);
            timerMilli0.Start(1);
            timerMicro1a.Start(500);

            timerStoppedMilli.Start(2);
            timerStoppedMilli.Stop();
            timerStoppedMicro.Start(1200);
            timerStoppedMicro.Stop();

            nexus.AdvanceTime(4);

            VerifyOrQuit(log.mCount == 5);
            VerifyOrQuit((log.mTags[0] == 4) && (log.mTimestamps[0] == baseUs + 500));
            VerifyOrQuit((log.mTags[1] == 1) && (log.mTimestamps[1] == baseUs + 1000));
            VerifyOrQuit((log.mTags[2] == 5) && (log.mTimestamps[2] == baseUs + 1500));
            VerifyOrQuit((log.mTags[3] == 3) && (log.mTimestamps[3] == baseUs + 2200));
            VerifyOrQuit((log.mTags[4] == 2) && (log.mTimestamps[4] == baseUs + 3000));
        }

        {
            TimerRecordContext ctxImm{&log, 101};
            TimerRecordContext ctxNextMs{&log, 102};
            TimerMilliContext  timerImm(node0.GetInstance(), HandleMilliTimer, &ctxImm);
            TimerMilliContext  timerNextMs(node0.GetInstance(), HandleMilliTimer, &ctxNextMs);
            SubMsAlarmContext  subMsCtx{&log, &timerImm, &timerNextMs};
            TestTimerMicro     timerSubMs(node0.GetInstance(), HandleSubMsMicroTimer, &subMsCtx);

            log.Clear();
            baseUs = nexus.GetNowMicro64();

            timerSubMs.Start(500);
            nexus.AdvanceTime(2);

            VerifyOrQuit(log.mCount == 3);
            VerifyOrQuit((log.mTags[0] == 100) && (log.mTimestamps[0] == baseUs + 500));
            VerifyOrQuit((log.mTags[1] == 101) && (log.mTimestamps[1] == baseUs + 500));
            VerifyOrQuit((log.mTags[2] == 102) && (log.mTimestamps[2] == baseUs + 1000));
        }

        {
            TimerRecordContext ctxResetMilli{&log, 201};
            TimerRecordContext ctxResetMicro{&log, 202};
            TimerRecordContext ctxPreResetTasklet{&log, 203};
            TimerRecordContext ctxPostResetTasklet{&log, 204};
            TimerMilliContext  timerResetMilli(node0.GetInstance(), HandleMilliTimer, &ctxResetMilli);
            TestTimerMicro     timerResetMicro(node0.GetInstance(), HandleMicroTimer, &ctxResetMicro);
            TaskletContext     preResetTasklet(node0.GetInstance(), HandleTasklet, &ctxPreResetTasklet);
            Scheduler::EventId prevMilliEventId;

            log.Clear();

            timerResetMilli.Start(5);
            timerResetMicro.Start(2500);
            preResetTasklet.Post();
            prevMilliEventId = node0.mAlarmMilli.mEventId;
            VerifyOrQuit(node0.mAlarmMilli.mScheduled);
            VerifyOrQuit(prevMilliEventId != Scheduler::kInvalidEventId);
            VerifyOrQuit(node0.mAlarmMicro.mScheduled);
            VerifyOrQuit(node0.mAlarmMicro.mEventId != Scheduler::kInvalidEventId);
            VerifyOrQuit(node0.mPendingTasklet);

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
            VerifyOrQuit(node0.Get<ot::Radio::Radio>().IsEnabled());
            SuccessOrQuit(node0.Get<ot::Radio::Radio>().ScheduleTx(nexus.GetNowMicro64() + 3000));
            VerifyOrQuit(node0.mRadio.mScheduledTxPending);
            VerifyOrQuit(node0.mRadio.mScheduledTxEventId != Scheduler::kInvalidEventId);
#endif

            node0.Reset();

            VerifyOrQuit(node0.mAlarmMilli.mEventId != prevMilliEventId);
            VerifyOrQuit(!node0.mAlarmMicro.mScheduled);
            VerifyOrQuit(node0.mAlarmMicro.mEventId == Scheduler::kInvalidEventId);
            VerifyOrQuit(!node0.mRadio.mScheduledTxPending);
            VerifyOrQuit(node0.mRadio.mScheduledTxEventId == Scheduler::kInvalidEventId);
            VerifyOrQuit(nexus.GetScheduler().GetNextEventTimeUs(nextUs));
            VerifyOrQuit(nextUs > nexus.GetNowMicro64() + 10000);

            {
                TaskletContext postResetTasklet(node0.GetInstance(), HandleTasklet, &ctxPostResetTasklet);

                postResetTasklet.Post();
                nexus.AdvanceTime(0);
            }

            VerifyOrQuit((log.mCount == 1) && (log.mTags[0] == 204));

            nexus.AdvanceTime(10);
            VerifyOrQuit(log.mCount == 1);
        }

        {
            TimerRecordContext ctxCoreReset{&log, 301};
            TimerMilliContext  timerCoreReset(node1.GetInstance(), HandleMilliTimer, &ctxCoreReset);

            log.Clear();
            timerCoreReset.Start(5);
            VerifyOrQuit(nexus.GetScheduler().GetNextEventTimeUs(nextUs));

            nexus.Reset();
            VerifyOrQuit(!nexus.GetScheduler().GetNextEventTimeUs(nextUs));
            VerifyOrQuit(nexus.GetNowMicro64() == 0);

            nexus.AdvanceTime(20);
            VerifyOrQuit(log.mCount == 0);
        }
    }

    nexus.Reset();

    {
        Node              &wrapNode = nexus.CreateNode();
        TimerRecordContext ctxWrap{&log, 401};
        TestTimerMicro     timerWrap(wrapNode.GetInstance(), HandleMicroTimer, &ctxWrap);

        nexus.AdvanceTime(4294967);
        baseUs = nexus.GetNowMicro64();
        VerifyOrQuit(baseUs == 4294967000ULL);
        VerifyOrQuit(TimerMicro::GetNow().GetValue() == 0xfffffed8u);

        log.Clear();
        timerWrap.Start(1000);
        nexus.AdvanceTime(2);

        VerifyOrQuit(log.mCount == 1);
        VerifyOrQuit((log.mTags[0] == 401) && (log.mTimestamps[0] == baseUs + 1000));
    }

    nexus.Reset();

    {
        Node              &wrapNode = nexus.CreateNode();
        TimerRecordContext ctxMilliWrap{&log, 402};
        TimerMilliContext  timerMilliWrap(wrapNode.GetInstance(), HandleMilliTimer, &ctxMilliWrap);

        nexus.AdvanceTime(0x80000000u);
        nexus.AdvanceTime(0x7ffffff0u);
        baseUs = nexus.GetNowMicro64();
        VerifyOrQuit(TimerMilli::GetNow().GetValue() == 0xfffffff0u);

        log.Clear();
        timerMilliWrap.Start(32);
        nexus.AdvanceTime(40);

        VerifyOrQuit(log.mCount == 1);
        VerifyOrQuit((log.mTags[0] == 402) && (log.mTimestamps[0] == baseUs + 32000ULL));
    }
}

static void TestAdvanceTimeUs(void)
{
    static constexpr uint64_t kRadioSeed = 101;
    static constexpr uint32_t kStepCount = 10;
    static constexpr uint64_t kStepUs    = 100;

    Core     nexus;
    EventLog log;
    uint64_t baseUs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestAdvanceTimeUs");

    VerifyOrQuit(nexus.GetNowMicro64() == 0);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 0);
    VerifyOrQuit(nexus.GetNow().GetValue() == 0);

    nexus.AdvanceTimeUs(0);
    VerifyOrQuit(nexus.GetNowMicro64() == 0);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 0);
    VerifyOrQuit(nexus.GetNow().GetValue() == 0);

    nexus.AdvanceTimeUs(1);
    VerifyOrQuit(nexus.GetNowMicro64() == 1);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 1);
    VerifyOrQuit(nexus.GetNow().GetValue() == 0);

    nexus.AdvanceTimeUs(250);
    VerifyOrQuit(nexus.GetNowMicro64() == 251);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 251);
    VerifyOrQuit(nexus.GetNow().GetValue() == 0);

    nexus.AdvanceTimeUs(748);
    VerifyOrQuit(nexus.GetNowMicro64() == 999);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 999);
    VerifyOrQuit(nexus.GetNow().GetValue() == 0);

    nexus.AdvanceTimeUs(1);
    VerifyOrQuit(nexus.GetNowMicro64() == 1000);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 1000);
    VerifyOrQuit(nexus.GetNow().GetValue() == 1);

    nexus.AdvanceTimeUs(250);
    VerifyOrQuit(nexus.GetNowMicro64() == 1250);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 1250);
    VerifyOrQuit(nexus.GetNow().GetValue() == 1);

    nexus.AdvanceTimeUs(750);
    VerifyOrQuit(nexus.GetNowMicro64() == 2000);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 2000);
    VerifyOrQuit(nexus.GetNow().GetValue() == 2);

    nexus.AdvanceTimeUs(250);
    nexus.AdvanceTime(1);
    VerifyOrQuit(nexus.GetNowMicro64() == 3250);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 3250);
    VerifyOrQuit(nexus.GetNow().GetValue() == 3);

    nexus.AdvanceTimeUs(750);
    VerifyOrQuit(nexus.GetNowMicro64() == 4000);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 4000);
    VerifyOrQuit(nexus.GetNow().GetValue() == 4);

    {
        Node &node0 = nexus.CreateNode();

        nexus.AdvanceTimeUs(250);
        baseUs = nexus.GetNowMicro64();
        VerifyOrQuit(baseUs == 4250);

        {
            TimerRecordContext ctxTasklet{&log, 1};
            TimerRecordContext ctxZeroMicro{&log, 2};
            TaskletContext     tasklet(node0.GetInstance(), HandleTasklet, &ctxTasklet);
            TestTimerMicro     timerZero(node0.GetInstance(), HandleMicroTimer, &ctxZeroMicro);

            log.Clear();
            tasklet.Post();
            timerZero.Start(0);
            nexus.AdvanceTimeUs(0);

            VerifyOrQuit(nexus.GetNowMicro64() == baseUs);
            VerifyOrQuit(nexus.GetNowMicro().GetValue() == 4250);
            VerifyOrQuit(nexus.GetNow().GetValue() == 4);
            VerifyOrQuit(log.mCount == 2);
            VerifyOrQuit((log.mTags[0] == 1) && (log.mTimestamps[0] == baseUs));
            VerifyOrQuit((log.mTags[1] == 2) && (log.mTimestamps[1] == baseUs));
        }

        nexus.AdvanceTimeUs(750);
        baseUs = nexus.GetNowMicro64();
        VerifyOrQuit(baseUs == 5000);

        {
            TimerRecordContext ctxMicro1{&log, 11};
            TimerRecordContext ctxMicro250{&log, 12};
            TimerRecordContext ctxMicro750{&log, 13};
            TimerRecordContext ctxMilli1{&log, 14};
            TestTimerMicro     timerMicro1(node0.GetInstance(), HandleMicroTimer, &ctxMicro1);
            TestTimerMicro     timerMicro250(node0.GetInstance(), HandleMicroTimer, &ctxMicro250);
            TestTimerMicro     timerMicro750(node0.GetInstance(), HandleMicroTimer, &ctxMicro750);
            TimerMilliContext  timerMilli1(node0.GetInstance(), HandleMilliTimer, &ctxMilli1);

            log.Clear();
            timerMicro1.Start(1);
            timerMicro250.Start(250);
            timerMicro750.Start(750);
            timerMilli1.Start(1);

            nexus.AdvanceTimeUs(0);
            VerifyOrQuit(log.mCount == 0);
            VerifyOrQuit(nexus.GetNowMicro64() == baseUs);

            nexus.AdvanceTimeUs(1);
            VerifyOrQuit(nexus.GetNowMicro64() == baseUs + 1);
            VerifyOrQuit(nexus.GetNowMicro().GetValue() == 5001);
            VerifyOrQuit(nexus.GetNow().GetValue() == 5);
            VerifyOrQuit(log.mCount == 1);
            VerifyOrQuit((log.mTags[0] == 11) && (log.mTimestamps[0] == baseUs + 1));

            nexus.AdvanceTimeUs(248);
            VerifyOrQuit(nexus.GetNowMicro64() == baseUs + 249);
            VerifyOrQuit(log.mCount == 1);

            nexus.AdvanceTimeUs(1);
            VerifyOrQuit(nexus.GetNowMicro64() == baseUs + 250);
            VerifyOrQuit(nexus.GetNowMicro().GetValue() == 5250);
            VerifyOrQuit(nexus.GetNow().GetValue() == 5);
            VerifyOrQuit(log.mCount == 2);
            VerifyOrQuit((log.mTags[1] == 12) && (log.mTimestamps[1] == baseUs + 250));

            nexus.AdvanceTimeUs(500);
            VerifyOrQuit(nexus.GetNowMicro64() == baseUs + 750);
            VerifyOrQuit(nexus.GetNowMicro().GetValue() == 5750);
            VerifyOrQuit(nexus.GetNow().GetValue() == 5);
            VerifyOrQuit(log.mCount == 3);
            VerifyOrQuit((log.mTags[2] == 13) && (log.mTimestamps[2] == baseUs + 750));

            nexus.AdvanceTimeUs(249);
            VerifyOrQuit(nexus.GetNowMicro64() == baseUs + 999);
            VerifyOrQuit(nexus.GetNow().GetValue() == 5);
            VerifyOrQuit(log.mCount == 3);

            nexus.AdvanceTimeUs(1);
            VerifyOrQuit(nexus.GetNowMicro64() == baseUs + 1000);
            VerifyOrQuit(nexus.GetNowMicro().GetValue() == 6000);
            VerifyOrQuit(nexus.GetNow().GetValue() == 6);
            VerifyOrQuit(log.mCount == 4);
            VerifyOrQuit((log.mTags[3] == 14) && (log.mTimestamps[3] == baseUs + 1000));

            nexus.AdvanceTimeUs(250);
            baseUs = nexus.GetNowMicro64();
            VerifyOrQuit(baseUs == 6250);

            log.Clear();
            timerMicro1.Start(100);
            timerMicro250.Start(250);
            timerMicro750.Start(750);

            nexus.AdvanceTimeUs(750);
            VerifyOrQuit(nexus.GetNowMicro64() == baseUs + 750);
            VerifyOrQuit(nexus.GetNow().GetValue() == 7);
            VerifyOrQuit(log.mCount == 3);
            VerifyOrQuit((log.mTags[0] == 11) && (log.mTimestamps[0] == baseUs + 100));
            VerifyOrQuit((log.mTags[1] == 12) && (log.mTimestamps[1] == baseUs + 250));
            VerifyOrQuit((log.mTags[2] == 13) && (log.mTimestamps[2] == baseUs + 750));
        }
    }

    nexus.Reset();

    {
        Node              &wrapNode = nexus.CreateNode();
        TimerRecordContext ctxWrap{&log, 21};
        TestTimerMicro     timerWrap(wrapNode.GetInstance(), HandleMicroTimer, &ctxWrap);

        nexus.AdvanceTimeUs(0xfffffff0ULL);
        VerifyOrQuit(nexus.GetNowMicro64() == 0xfffffff0ULL);
        VerifyOrQuit(nexus.GetNowMicro().GetValue() == 0xfffffff0u);
        VerifyOrQuit(nexus.GetNow().GetValue() == 4294967u);

        log.Clear();
        timerWrap.Start(32);

        nexus.AdvanceTimeUs(16);
        VerifyOrQuit(nexus.GetNowMicro64() == 0x100000000ULL);
        VerifyOrQuit(nexus.GetNowMicro().GetValue() == 0u);
        VerifyOrQuit(nexus.GetNow().GetValue() == 4294967u);
        VerifyOrQuit(log.mCount == 0);

        nexus.AdvanceTimeUs(16);
        VerifyOrQuit(nexus.GetNowMicro64() == 0x100000010ULL);
        VerifyOrQuit(nexus.GetNowMicro().GetValue() == 16u);
        VerifyOrQuit(nexus.GetNow().GetValue() == 4294967u);
        VerifyOrQuit(log.mCount == 1);
        VerifyOrQuit((log.mTags[0] == 21) && (log.mTimestamps[0] == 0x100000010ULL));
    }

    nexus.Reset();

    {
        static constexpr uint64_t kMaxUint32 = NumericLimits<uint32_t>::kMax;
        static constexpr uint64_t kStartUs   = (kMaxUint32 * 1000ULL) + 500ULL;
        static constexpr uint64_t kWrapUs    = (kMaxUint32 + 1ULL) * 1000ULL;

        SuccessOrQuit(nexus.SetStartTimeUs(kStartUs));

        {
            Node              &wrapNode = nexus.CreateNode();
            TimerRecordContext ctxMilliWrap{&log, 22};
            TimerMilliContext  timerMilliWrap(wrapNode.GetInstance(), HandleMilliTimer, &ctxMilliWrap);

            VerifyOrQuit(nexus.GetNowMicro64() == kStartUs);
            VerifyOrQuit(nexus.GetNow().GetValue() == NumericLimits<uint32_t>::kMax);

            log.Clear();
            timerMilliWrap.Start(1);

            nexus.AdvanceTimeUs(499);
            VerifyOrQuit(nexus.GetNowMicro64() == kStartUs + 499ULL);
            VerifyOrQuit(nexus.GetNow().GetValue() == NumericLimits<uint32_t>::kMax);
            VerifyOrQuit(log.mCount == 0);

            nexus.AdvanceTimeUs(1);
            VerifyOrQuit(nexus.GetNowMicro64() == kWrapUs);
            VerifyOrQuit(nexus.GetNow().GetValue() == 0u);
            VerifyOrQuit(log.mCount == 1);
            VerifyOrQuit((log.mTags[0] == 22) && (log.mTimestamps[0] == kWrapUs));
        }
    }

    nexus.Reset();

    {
        TimerRecordContext ctxMax{&log, 31};

        log.Clear();
        nexus.AdvanceTimeUs(1000);
        VerifyOrQuit(nexus.GetScheduler().ScheduleAt(NumericLimits<uint64_t>::kMax, HandleCoreLoggedEvent, &ctxMax) !=
                     Scheduler::kInvalidEventId);

        nexus.AdvanceTimeUs(NumericLimits<uint64_t>::kMax);
        VerifyOrQuit(nexus.GetNowMicro64() == NumericLimits<uint64_t>::kMax);
        VerifyOrQuit(log.mCount == 1);
        VerifyOrQuit((log.mTags[0] == 31) && (log.mTimestamps[0] == NumericLimits<uint64_t>::kMax));
    }

    nexus.Reset();

    {
        TimerRecordContext ctxMaxMs{&log, 32};

        log.Clear();
        SuccessOrQuit(nexus.SetStartTimeUs(NumericLimits<uint64_t>::kMax - 500ULL));

        {
            Node              &satNode = nexus.CreateNode();
            TimerRecordContext ctxMicroAtMax{&log, 33};
            TimerRecordContext ctxMicroPastMax{&log, 34};
            TimerRecordContext ctxMilliPastMax{&log, 35};
            TestTimerMicro     timerMicroAtMax(satNode.GetInstance(), HandleMicroTimer, &ctxMicroAtMax);
            TestTimerMicro     timerMicroPastMax(satNode.GetInstance(), HandleMicroTimer, &ctxMicroPastMax);
            TimerMilliContext  timerMilliPastMax(satNode.GetInstance(), HandleMilliTimer, &ctxMilliPastMax);

            VerifyOrQuit(nexus.GetScheduler().ScheduleAt(NumericLimits<uint64_t>::kMax, HandleCoreLoggedEvent,
                                                         &ctxMaxMs) != Scheduler::kInvalidEventId);

            timerMilliPastMax.Start(1);
            timerMicroAtMax.Start(500);
            timerMicroPastMax.Start(600);

            nexus.AdvanceTime(1);
            VerifyOrQuit(nexus.GetNowMicro64() == NumericLimits<uint64_t>::kMax);
            VerifyOrQuit(log.mCount == 2);
            VerifyOrQuit((log.mTags[0] == 32) && (log.mTimestamps[0] == NumericLimits<uint64_t>::kMax));
            VerifyOrQuit((log.mTags[1] == 33) && (log.mTimestamps[1] == NumericLimits<uint64_t>::kMax));

            nexus.AdvanceTimeUs(0);
            VerifyOrQuit(nexus.GetNowMicro64() == NumericLimits<uint64_t>::kMax);
            VerifyOrQuit(log.mCount == 2);
        }
    }

    nexus.Reset();

    {
        InfraIfLinkParams              params;
        InfraIfLinkModel::SubmitResult submitResult;

        params.mEnabled    = true;
        params.mBitrateBps = 8000000ULL;
        nexus.SetInfraIfLinkParams(params);

        submitResult = nexus.GetInfraIfLinkModel().Submit(1, 100, nexus.GetNowMicro64());
        VerifyOrQuit(submitResult.mAccepted);
        VerifyOrQuit(submitResult.mTxEndUs == 100ULL);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 1);

        nexus.AdvanceTimeUs(99);
        VerifyOrQuit(nexus.GetNowMicro64() == 99ULL);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 1);

        nexus.AdvanceTimeUs(1);
        VerifyOrQuit(nexus.GetNowMicro64() == 100ULL);
        VerifyOrQuit(nexus.GetInfraIfLinkModel().GetStats().mCurrentQueuePackets == 0);

        nexus.SetInfraIfLinkParams(InfraIfLinkParams{});
    }

    nexus.Reset();

    {
        RadioModel::Params params = RadioModel::Params::FromPreset(RadioModel::kMutualInterference);
        int16_t            initialRssi;
        int16_t            stepSamples[kStepCount];
        bool               rssiChanged = false;

        params.mShadowFadingSigmaDb  = 0.0;
        params.mTimeFadingSigmaMaxDb = 20.0;
        params.mMeanTimeFadingChange = 0.0002;

        nexus.SetRandomSeed(kRadioSeed);
        nexus.GetRadioModel().SetParams(params);

        {
            Node &txNode = nexus.CreateNode();
            Node &rxNode = nexus.CreateNode();

            txNode.SetPosition(0.0f, 0.0f, 0.0f);
            rxNode.SetPosition(100.0f, 0.0f, 0.0f);

            initialRssi = nexus.GetRadioModel().ComputeRssi(txNode, rxNode);
            VerifyOrQuit(initialRssi != RadioModel::kRssiOutOfRange);

            nexus.AdvanceTimeUs(0);
            VerifyOrQuit(nexus.GetRadioModel().ComputeRssi(txNode, rxNode) == initialRssi);

            for (uint32_t i = 0; i < kStepCount; i++)
            {
                nexus.AdvanceTimeUs(kStepUs);
                stepSamples[i] = nexus.GetRadioModel().ComputeRssi(txNode, rxNode);

                if (stepSamples[i] != initialRssi)
                {
                    rssiChanged = true;
                }
            }

            VerifyOrQuit(rssiChanged);
            VerifyOrQuit(nexus.GetNowMicro64() == kStepCount * kStepUs);
        }

        nexus.Reset();
        nexus.SetRandomSeed(kRadioSeed);
        nexus.GetRadioModel().SetParams(params);

        {
            Node             &txNode = nexus.CreateNode();
            Node             &rxNode = nexus.CreateNode();
            int16_t           eventSamples[kStepCount];
            uint64_t          eventTimestamps[kStepCount];
            RssiSampleContext sampleCtx{&nexus.GetRadioModel(), &txNode,    &rxNode, eventSamples,
                                        eventTimestamps,        kStepCount, 0};

            txNode.SetPosition(0.0f, 0.0f, 0.0f);
            rxNode.SetPosition(100.0f, 0.0f, 0.0f);

            VerifyOrQuit(nexus.GetRadioModel().ComputeRssi(txNode, rxNode) == initialRssi);

            for (uint32_t i = 0; i < kStepCount; i++)
            {
                VerifyOrQuit(nexus.GetScheduler().ScheduleAt((i + 1) * kStepUs, HandleRssiSampleEvent, &sampleCtx) !=
                             Scheduler::kInvalidEventId);
            }

            nexus.AdvanceTimeUs(kStepCount * kStepUs);
            VerifyOrQuit(nexus.GetNowMicro64() == kStepCount * kStepUs);
            VerifyOrQuit(sampleCtx.mCount == kStepCount);

            for (uint32_t i = 0; i < kStepCount; i++)
            {
                VerifyOrQuit(eventTimestamps[i] == (i + 1) * kStepUs);
                VerifyOrQuit(eventSamples[i] == stepSamples[i]);
            }
        }
    }
}

static void TestMultiNodeNetwork(void)
{
    Core  nexus;
    Node &leader = nexus.CreateNode();
    Node &router = nexus.CreateNode();
    Node &med    = nexus.CreateNode();
    Node &sed    = nexus.CreateNode();

    Log("---------------------------------------------------------------------------------------");
    Log("TestMultiNodeNetwork");

    nexus.AdvanceTime(0);

#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    for (Node &node : nexus.GetNodes())
    {
        SuccessOrQuit(node.Get<Dns::Multicast::Core>().SetEnabled(true, 1));
    }
#endif

    leader.Form();
    nexus.AdvanceTime(kFormTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    med.Join(router, Node::kAsMed);
    sed.Join(router, Node::kAsSed);
    SuccessOrQuit(sed.Get<DataPollSender>().SetExternalPollPeriod(kSedPollPeriod));
    nexus.AdvanceTime(kAttachAsChildTime);
    VerifyOrQuit(med.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(sed.Get<Mle::Mle>().IsChild());

    nexus.SendAndVerifyEchoRequest(med, leader.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(leader, med.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(sed, leader.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(leader, sed.Get<Mle::Mle>().GetMeshLocalEid());
}

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
struct ScheduledTxRxContext : public Clearable<ScheduledTxRxContext>
{
    ScheduledTxRxContext(void) { Clear(); }

    bool     mReceived;
    uint64_t mTimestamp;
    uint8_t  mChannel;
};

static void HandleScheduledTxPcapRx(const otRadioFrame *aFrame, bool aIsTx, void *aContext)
{
    ScheduledTxRxContext *context = static_cast<ScheduledTxRxContext *>(aContext);

    if (!aIsTx)
    {
        context->mReceived  = true;
        context->mTimestamp = aFrame->mInfo.mRxInfo.mTimestamp;
        context->mChannel   = aFrame->mChannel;
    }
}
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

#if OPENTHREAD_CONFIG_TCP_ENABLE
struct TcpEndpointContext
{
    void Initialize(Node &aNode)
    {
        otTcpEndpointInitializeArgs args;

        ClearAllBytes(mEndpoint);
        ClearAllBytes(mReceiveBuffer);
        ClearAllBytes(mReceivedData);
        mReceivedLength = 0;
        mEstablished    = false;
        mSendDone       = false;
        mDisconnected   = false;

        ClearAllBytes(args);
        args.mContext                  = this;
        args.mEstablishedCallback      = HandleEstablished;
        args.mSendDoneCallback         = HandleSendDone;
        args.mReceiveAvailableCallback = HandleReceiveAvailable;
        args.mDisconnectedCallback     = HandleDisconnected;
        args.mReceiveBuffer            = mReceiveBuffer;
        args.mReceiveBufferSize        = sizeof(mReceiveBuffer);

        SuccessOrQuit(mEndpoint.Initialize(aNode, args));
    }

    static void HandleEstablished(otTcpEndpoint *aEndpoint)
    {
        TcpEndpointContext *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mEstablished = true;
    }

    static void HandleSendDone(otTcpEndpoint *aEndpoint, otLinkedBuffer *aData)
    {
        OT_UNUSED_VARIABLE(aData);

        TcpEndpointContext *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mSendDone = true;
    }

    static void HandleReceiveAvailable(otTcpEndpoint *aEndpoint,
                                       size_t         aBytesAvailable,
                                       bool           aEndOfStream,
                                       size_t         aBytesRemaining)
    {
        OT_UNUSED_VARIABLE(aEndOfStream);
        OT_UNUSED_VARIABLE(aBytesRemaining);

        TcpEndpointContext   *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());
        const otLinkedBuffer *buffer  = nullptr;
        size_t                total   = 0;

        VerifyOrQuit(context != nullptr);

        if (aBytesAvailable > 0)
        {
            SuccessOrQuit(context->mEndpoint.ReceiveByReference(buffer));

            for (; buffer != nullptr; buffer = buffer->mNext)
            {
                VerifyOrQuit((context->mReceivedLength + buffer->mLength) <= sizeof(context->mReceivedData));
                memcpy(&context->mReceivedData[context->mReceivedLength], buffer->mData, buffer->mLength);
                context->mReceivedLength += buffer->mLength;
                total += buffer->mLength;
            }

            VerifyOrQuit(total == aBytesAvailable);
            SuccessOrQuit(context->mEndpoint.CommitReceive(total, 0));
        }
    }

    static void HandleDisconnected(otTcpEndpoint *aEndpoint, otTcpDisconnectedReason aReason)
    {
        OT_UNUSED_VARIABLE(aReason);

        TcpEndpointContext *context = static_cast<TcpEndpointContext *>(AsCoreType(aEndpoint).GetContext());

        VerifyOrQuit(context != nullptr);
        context->mDisconnected = true;
    }

    Ip6::Tcp::Endpoint mEndpoint;
    uint8_t            mReceiveBuffer[OT_TCP_RECEIVE_BUFFER_SIZE_FEW_HOPS];
    uint8_t            mReceivedData[64];
    size_t             mReceivedLength;
    bool               mEstablished;
    bool               mSendDone;
    bool               mDisconnected;
};

struct TcpListenerContext
{
    void Initialize(Node &aNode, TcpEndpointContext &aAcceptEndpoint)
    {
        otTcpListenerInitializeArgs args;

        ClearAllBytes(mListener);
        mAcceptEndpoint = &aAcceptEndpoint;
        mAcceptDone     = false;

        ClearAllBytes(args);
        args.mContext             = this;
        args.mAcceptReadyCallback = HandleAcceptReady;
        args.mAcceptDoneCallback  = HandleAcceptDone;

        SuccessOrQuit(mListener.Initialize(aNode, args));
    }

    static otTcpIncomingConnectionAction HandleAcceptReady(otTcpListener    *aListener,
                                                           const otSockAddr *aPeer,
                                                           otTcpEndpoint   **aAcceptInto)
    {
        OT_UNUSED_VARIABLE(aPeer);

        TcpListenerContext *context = static_cast<TcpListenerContext *>(AsCoreType(aListener).GetContext());

        VerifyOrQuit(context != nullptr);
        VerifyOrQuit(context->mAcceptEndpoint != nullptr);
        *aAcceptInto = &context->mAcceptEndpoint->mEndpoint;

        return OT_TCP_INCOMING_CONNECTION_ACTION_ACCEPT;
    }

    static void HandleAcceptDone(otTcpListener *aListener, otTcpEndpoint *aEndpoint, const otSockAddr *aPeer)
    {
        OT_UNUSED_VARIABLE(aPeer);

        TcpListenerContext *context = static_cast<TcpListenerContext *>(AsCoreType(aListener).GetContext());

        VerifyOrQuit(context != nullptr);
        VerifyOrQuit(aEndpoint == &context->mAcceptEndpoint->mEndpoint);
        context->mAcceptDone = true;
    }

    Ip6::Tcp::Listener  mListener;
    TcpEndpointContext *mAcceptEndpoint;
    bool                mAcceptDone;
};
#endif // OPENTHREAD_CONFIG_TCP_ENABLE

static void TestSetStartTimeUsApi(void)
{
    Core     nexus;
    EventLog log;

    Log("---------------------------------------------------------------------------------------");
    Log("TestSetStartTimeUsApi");

    VerifyOrQuit(nexus.GetNowMicro64() == 0);
    VerifyOrQuit(nexus.GetNow().GetValue() == 0);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 0);

    SuccessOrQuit(nexus.SetStartTimeUs(1234567ULL));
    VerifyOrQuit(nexus.GetNowMicro64() == 1234567ULL);
    VerifyOrQuit(nexus.GetNow().GetValue() == 1234u);
    VerifyOrQuit(nexus.GetNowMicro().GetValue() == 1234567u);
    VerifyOrQuit(otPlatTimeGet() == 1234567ULL);
    VerifyOrQuit(otPlatAlarmMilliGetNow() == 1234u);
    VerifyOrQuit(otPlatAlarmMicroGetNow() == 1234567u);

    SuccessOrQuit(nexus.SetStartTimeUs(9876543210ULL));
    VerifyOrQuit(nexus.GetNowMicro64() == 9876543210ULL);

    {
        TimerRecordContext eventCtx{&log, 1};
        Scheduler::EventId eventId;

        eventId = nexus.GetScheduler().ScheduleAt(9876544000ULL, HandleCoreLoggedEvent, &eventCtx);
        VerifyOrQuit(eventId != Scheduler::kInvalidEventId);

        VerifyOrQuit(nexus.SetStartTimeUs(5000ULL) == kErrorInvalidState);
        VerifyOrQuit(nexus.GetNowMicro64() == 9876543210ULL);

        nexus.GetScheduler().Cancel(eventId);
        SuccessOrQuit(nexus.SetStartTimeUs(5000ULL));
        VerifyOrQuit(nexus.GetNowMicro64() == 5000ULL);
    }

    {
        Node    &node   = nexus.CreateNode();
        uint32_t nodeId = node.GetId();

        VerifyOrQuit(nexus.SetStartTimeUs(9999ULL) == kErrorInvalidState);
        VerifyOrQuit(nexus.GetNowMicro64() == 5000ULL);

        SuccessOrQuit(nexus.RemoveNode(nodeId));
        SuccessOrQuit(nexus.SetStartTimeUs(7777ULL));
        VerifyOrQuit(nexus.GetNowMicro64() == 7777ULL);
    }

    {
        nexus.CreateNode();
        nexus.AdvanceTime(15);
        VerifyOrQuit(nexus.GetNowMicro64() == 22777ULL);

        nexus.Reset();
        VerifyOrQuit(nexus.GetNowMicro64() == 0);
        VerifyOrQuit(nexus.GetNow().GetValue() == 0);
        VerifyOrQuit(nexus.GetNowMicro().GetValue() == 0);

        SuccessOrQuit(nexus.SetStartTimeUs(42000000ULL));
        VerifyOrQuit(nexus.GetNowMicro64() == 42000000ULL);
    }
}

static void TestTimerMicroWraparound(void)
{
    static constexpr uint64_t kMaxUint32 = NumericLimits<uint32_t>::kMax;
    static constexpr uint64_t kStartUs   = kMaxUint32 - 50000ULL;

    Core     nexus;
    EventLog log;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTimerMicroWraparound");

    SuccessOrQuit(nexus.SetStartTimeUs(kStartUs));

    {
        Node              &node = nexus.CreateNode();
        TimerRecordContext ctxBefore{&log, 1};
        TimerRecordContext ctxAtMax{&log, 2};
        TimerRecordContext ctxAtZero{&log, 3};
        TimerRecordContext ctxAcross{&log, 4};
        TestTimerMicro     timerBefore(node.GetInstance(), HandleMicroTimer, &ctxBefore);
        TestTimerMicro     timerAtMax(node.GetInstance(), HandleMicroTimer, &ctxAtMax);
        TestTimerMicro     timerAtZero(node.GetInstance(), HandleMicroTimer, &ctxAtZero);
        TestTimerMicro     timerAcross(node.GetInstance(), HandleMicroTimer, &ctxAcross);

        VerifyOrQuit(nexus.GetNowMicro64() == kStartUs);
        VerifyOrQuit(TimerMicro::GetNow().GetValue() == static_cast<uint32_t>(kStartUs));

        log.Clear();
        timerBefore.Start(10000);
        timerAtMax.Start(50000);
        timerAtZero.Start(50001);
        timerAcross.Start(75000);

        nexus.AdvanceTime(80);

        VerifyOrQuit(log.mCount == 4);
        VerifyOrQuit((log.mTags[0] == 1) && (log.mTimestamps[0] == (kStartUs + 10000ULL)));
        VerifyOrQuit((log.mTags[1] == 2) && (log.mTimestamps[1] == kMaxUint32));
        VerifyOrQuit((log.mTags[2] == 3) && (log.mTimestamps[2] == (kMaxUint32 + 1ULL)));
        VerifyOrQuit((log.mTags[3] == 4) && (log.mTimestamps[3] == (kStartUs + 75000ULL)));
        VerifyOrQuit(TimerMicro::GetNow().GetValue() == static_cast<uint32_t>(kStartUs + 80000ULL));
    }

    nexus.Reset();
    SuccessOrQuit(nexus.SetStartTimeUs(kStartUs));

    {
        static constexpr uint32_t kPreWrapT0    = 0xffffd8f0u;
        static constexpr uint32_t kFutureDtUs   = 25000u;
        static constexpr uint32_t kExpiredDtUs  = 10000u;
        static constexpr uint32_t kPostWrapDtUs = 12345u;

        Node              &node = nexus.CreateNode();
        TimerRecordContext ctxPreWrapFuture{&log, 10};
        TimerRecordContext ctxPreWrapExpired{&log, 11};
        TimerRecordContext ctxPostWrap{&log, 12};
        TestTimerMicro     timerPreWrapFuture(node.GetInstance(), HandleMicroTimer, &ctxPreWrapFuture);
        TestTimerMicro     timerPreWrapExpired(node.GetInstance(), HandleMicroTimer, &ctxPreWrapExpired);
        TestTimerMicro     timerPostWrap(node.GetInstance(), HandleMicroTimer, &ctxPostWrap);
        uint64_t           nowAfterWrapUs;
        uint32_t           nowAfterWrap32;
        uint32_t           elapsedUs;
        uint64_t           expectedFutureUs;
        uint64_t           nextUs = 0;

        nexus.AdvanceTime(55);
        nowAfterWrapUs = nexus.GetNowMicro64();
        nowAfterWrap32 = TimerMicro::GetNow().GetValue();
        VerifyOrQuit(nowAfterWrap32 == 4999u);

        elapsedUs        = nowAfterWrap32 - kPreWrapT0;
        expectedFutureUs = nowAfterWrapUs + static_cast<uint64_t>(kFutureDtUs - elapsedUs);

        log.Clear();
        timerPreWrapFuture.StartAt(TimeMicro(kPreWrapT0), kFutureDtUs);
        otPlatAlarmMicroStartAt(&node.GetInstance(), kPreWrapT0, kFutureDtUs);
        VerifyOrQuit(nexus.GetScheduler().GetNextEventTimeUs(nextUs) && (nextUs == expectedFutureUs));

        nexus.AdvanceTime(15);
        VerifyOrQuit(log.mCount == 1);
        VerifyOrQuit((log.mTags[0] == 10) && (log.mTimestamps[0] == expectedFutureUs));

        log.Clear();
        nowAfterWrapUs = nexus.GetNowMicro64();
        timerPreWrapExpired.StartAt(TimeMicro(kPreWrapT0), kExpiredDtUs);
        otPlatAlarmMicroStartAt(&node.GetInstance(), kPreWrapT0, kExpiredDtUs);
        VerifyOrQuit(nexus.GetScheduler().GetNextEventTimeUs(nextUs) && (nextUs == nowAfterWrapUs));

        nexus.AdvanceTime(0);
        VerifyOrQuit(log.mCount == 1);
        VerifyOrQuit((log.mTags[0] == 11) && (log.mTimestamps[0] == nowAfterWrapUs));

        log.Clear();
        nowAfterWrapUs = nexus.GetNowMicro64();
        nowAfterWrap32 = TimerMicro::GetNow().GetValue();
        timerPostWrap.StartAt(TimeMicro(nowAfterWrap32), kPostWrapDtUs);
        otPlatAlarmMicroStartAt(&node.GetInstance(), nowAfterWrap32, kPostWrapDtUs);
        VerifyOrQuit(nexus.GetScheduler().GetNextEventTimeUs(nextUs) && (nextUs == (nowAfterWrapUs + kPostWrapDtUs)));

        nexus.AdvanceTime(15);
        VerifyOrQuit(log.mCount == 1);
        VerifyOrQuit((log.mTags[0] == 12) && (log.mTimestamps[0] == (nowAfterWrapUs + kPostWrapDtUs)));
    }
}

static void TestTimerMilliWraparound(void)
{
    static constexpr uint64_t kMaxUint32 = NumericLimits<uint32_t>::kMax;
    static constexpr uint64_t kStartUs   = (kMaxUint32 - 5000ULL) * 1000ULL;

    Core     nexus;
    EventLog log;

    Log("---------------------------------------------------------------------------------------");
    Log("TestTimerMilliWraparound");

    SuccessOrQuit(nexus.SetStartTimeUs(kStartUs));

    {
        Node              &node = nexus.CreateNode();
        TimerRecordContext ctxBefore{&log, 1};
        TimerRecordContext ctxAtMax{&log, 2};
        TimerRecordContext ctxAtZero{&log, 3};
        TimerRecordContext ctxAcross{&log, 4};
        TimerMilliContext  timerBefore(node.GetInstance(), HandleMilliTimer, &ctxBefore);
        TimerMilliContext  timerAtMax(node.GetInstance(), HandleMilliTimer, &ctxAtMax);
        TimerMilliContext  timerAtZero(node.GetInstance(), HandleMilliTimer, &ctxAtZero);
        TimerMilliContext  timerAcross(node.GetInstance(), HandleMilliTimer, &ctxAcross);

        VerifyOrQuit(nexus.GetNowMicro64() == kStartUs);
        VerifyOrQuit(TimerMilli::GetNow().GetValue() == (NumericLimits<uint32_t>::kMax - 5000u));

        log.Clear();
        timerBefore.Start(2000);
        timerAtMax.Start(5000);
        timerAtZero.Start(5001);
        timerAcross.Start(8000);

        nexus.AdvanceTime(10000);

        VerifyOrQuit(log.mCount == 4);
        VerifyOrQuit((log.mTags[0] == 1) && (log.mTimestamps[0] == (kStartUs + 2000000ULL)));
        VerifyOrQuit((log.mTags[1] == 2) && (log.mTimestamps[1] == (kMaxUint32 * 1000ULL)));
        VerifyOrQuit((log.mTags[2] == 3) && (log.mTimestamps[2] == ((kMaxUint32 + 1ULL) * 1000ULL)));
        VerifyOrQuit((log.mTags[3] == 4) && (log.mTimestamps[3] == (kStartUs + 8000000ULL)));
        VerifyOrQuit(TimerMilli::GetNow().GetValue() == 4999u);
    }

    nexus.Reset();
    SuccessOrQuit(nexus.SetStartTimeUs(kStartUs));

    {
        static constexpr uint32_t kPreWrapT0    = 0xfffffff0u;
        static constexpr uint32_t kFutureDtMs   = 100u;
        static constexpr uint32_t kExpiredDtMs  = 10u;
        static constexpr uint32_t kPostWrapDtMs = 50u;

        Node              &node = nexus.CreateNode();
        TimerRecordContext ctxPreWrapFuture{&log, 10};
        TimerRecordContext ctxPreWrapExpired{&log, 11};
        TimerRecordContext ctxPostWrap{&log, 12};
        TimerMilliContext  timerPreWrapFuture(node.GetInstance(), HandleMilliTimer, &ctxPreWrapFuture);
        TimerMilliContext  timerPreWrapExpired(node.GetInstance(), HandleMilliTimer, &ctxPreWrapExpired);
        TimerMilliContext  timerPostWrap(node.GetInstance(), HandleMilliTimer, &ctxPostWrap);
        uint64_t           nowAfterWrapUs;
        uint32_t           nowAfterWrapMs;
        uint32_t           elapsedMs;
        uint64_t           expectedFutureUs;
        uint64_t           nextUs = 0;

        nexus.AdvanceTime(5006);
        nowAfterWrapUs = nexus.GetNowMicro64();
        nowAfterWrapMs = TimerMilli::GetNow().GetValue();
        VerifyOrQuit(nowAfterWrapMs == 5u);

        elapsedMs        = nowAfterWrapMs - kPreWrapT0;
        expectedFutureUs = nowAfterWrapUs + (static_cast<uint64_t>(kFutureDtMs - elapsedMs) * 1000ULL);

        log.Clear();
        timerPreWrapFuture.StartAt(TimeMilli(kPreWrapT0), kFutureDtMs);
        otPlatAlarmMilliStartAt(&node.GetInstance(), kPreWrapT0, kFutureDtMs);
        VerifyOrQuit(nexus.GetScheduler().GetNextEventTimeUs(nextUs) && (nextUs == expectedFutureUs));

        nexus.AdvanceTime(100);
        VerifyOrQuit(log.mCount == 1);
        VerifyOrQuit((log.mTags[0] == 10) && (log.mTimestamps[0] == expectedFutureUs));

        log.Clear();
        nowAfterWrapUs = nexus.GetNowMicro64();
        timerPreWrapExpired.StartAt(TimeMilli(kPreWrapT0), kExpiredDtMs);
        otPlatAlarmMilliStartAt(&node.GetInstance(), kPreWrapT0, kExpiredDtMs);
        VerifyOrQuit(nexus.GetScheduler().GetNextEventTimeUs(nextUs) && (nextUs == nowAfterWrapUs));

        nexus.AdvanceTime(0);
        VerifyOrQuit(log.mCount == 1);
        VerifyOrQuit((log.mTags[0] == 11) && (log.mTimestamps[0] == nowAfterWrapUs));

        log.Clear();
        nowAfterWrapUs = nexus.GetNowMicro64();
        nowAfterWrapMs = TimerMilli::GetNow().GetValue();
        timerPostWrap.StartAt(TimeMilli(nowAfterWrapMs), kPostWrapDtMs);
        otPlatAlarmMilliStartAt(&node.GetInstance(), nowAfterWrapMs, kPostWrapDtMs);
        VerifyOrQuit(nexus.GetScheduler().GetNextEventTimeUs(nextUs) &&
                     (nextUs == (nowAfterWrapUs + (static_cast<uint64_t>(kPostWrapDtMs) * 1000ULL))));

        nexus.AdvanceTime(60);
        VerifyOrQuit(log.mCount == 1);
        VerifyOrQuit((log.mTags[0] == 12) &&
                     (log.mTimestamps[0] == (nowAfterWrapUs + (static_cast<uint64_t>(kPostWrapDtMs) * 1000ULL))));
    }

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    nexus.Reset();
    SuccessOrQuit(nexus.SetStartTimeUs(kStartUs));

    {
        static constexpr uint8_t           kTxChannel      = 11;
        static constexpr Mac::PanId        kPanId          = 0xabcd;
        static constexpr Mac::ShortAddress kTxShortAddress = 0x1000;
        static constexpr Mac::ShortAddress kRxShortAddress = 0x2000;

        Node                   &txNode  = nexus.CreateNode();
        Node                   &rxNode  = nexus.CreateNode();
        Mac::TxFrame           &txFrame = txNode.Get<ot::Radio::Radio>().GetScheduledTxFrame();
        Mac::TxFrame::BuildInfo buildInfo;
        ScheduledTxRxContext    rxContext;
        uint64_t                txTime;

        AllowLinkBetween(txNode, rxNode);
        nexus.AdvanceTime(4999);
        VerifyOrQuit(TimerMilli::GetNow().GetValue() == (NumericLimits<uint32_t>::kMax - 1u));
        VerifyOrQuit(otPlatRadioGetNow(&txNode.GetInstance()) == nexus.GetNowMicro64());

        txNode.Get<ot::Radio::Radio>().SetPanId(kPanId);
        txNode.Get<ot::Radio::Radio>().SetShortAddress(kTxShortAddress);
        SuccessOrQuit(txNode.Get<ot::Radio::Radio>().Receive(kTxChannel));

        rxNode.Get<ot::Radio::Radio>().SetPanId(kPanId);
        rxNode.Get<ot::Radio::Radio>().SetShortAddress(kRxShortAddress);
        rxNode.Get<Mac::SubMac>().SetPcapCallback(HandleScheduledTxPcapRx, &rxContext);
        SuccessOrQuit(rxNode.Get<ot::Radio::Radio>().Receive(kTxChannel));

        buildInfo.mType    = Mac::Frame::kTypeData;
        buildInfo.mVersion = Mac::Frame::kVersion2006;
        buildInfo.mAddrs.mSource.SetShort(kTxShortAddress);
        buildInfo.mAddrs.mDestination.SetShort(kRxShortAddress);
        buildInfo.mPanIds.SetBothSourceDestination(kPanId);
        txFrame.PrepareHeadersWithEmptyPayload(buildInfo);
        txFrame.SetChannel(kTxChannel);
        txFrame.SetIsHeaderUpdated(true);
        txFrame.SetIsSecurityProcessed(true);

        txTime = otPlatRadioGetNow(&txNode.GetInstance()) + 3500ULL;
        SuccessOrQuit(otPlatRadioScheduleTx(&txNode.GetInstance(), txTime));
        VerifyOrQuit(txNode.mRadio.mScheduledTxPending);

        nexus.AdvanceTime(3);
        VerifyOrQuit(TimerMilli::GetNow().GetValue() == 1u);
        VerifyOrQuit(txNode.mRadio.mScheduledTxPending);
        VerifyOrQuit(!rxContext.mReceived);

        nexus.AdvanceTime(1);
        VerifyOrQuit(!txNode.mRadio.mScheduledTxPending);
        VerifyOrQuit(rxContext.mReceived);
        VerifyOrQuit(rxContext.mTimestamp == txTime);
        VerifyOrQuit(rxContext.mChannel == kTxChannel);
        VerifyOrQuit(txFrame.mInfo.mTxInfo.mTimestamp == txTime);
        VerifyOrQuit(otPlatRadioGetNow(&txNode.GetInstance()) == nexus.GetNowMicro64());
    }
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

#if OPENTHREAD_CONFIG_TCP_ENABLE
    nexus.Reset();
    SuccessOrQuit(nexus.SetStartTimeUs((kMaxUint32 - 25000ULL) * 1000ULL));

    {
        static constexpr uint16_t kServerPort    = 12345;
        static const char         kBeforeMsg[]   = "before-wrap";
        static const char         kAfterMsg[]    = "after-wrap";
        static const char         kAfterReply[]  = "reply-after-wrap";
        static constexpr size_t   kBeforeLen     = sizeof(kBeforeMsg) - 1;
        static constexpr size_t   kAfterLen      = sizeof(kAfterMsg) - 1;
        static constexpr size_t   kAfterReplyLen = sizeof(kAfterReply) - 1;

        Node              &leader = nexus.CreateNode();
        Node              &child  = nexus.CreateNode();
        TcpEndpointContext serverCtx;
        TcpEndpointContext clientCtx;
        TcpListenerContext listenerCtx;
        Ip6::SockAddr      listenSockAddr;
        Ip6::SockAddr      serverSockAddr;
        otLinkedBuffer     sendBuffer;

        nexus.AdvanceTime(0);

#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
        for (Node &node : nexus.GetNodes())
        {
            SuccessOrQuit(node.Get<Dns::Multicast::Core>().SetEnabled(true, 1));
        }
#endif

        leader.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        child.Join(leader, Node::kAsMed);
        nexus.AdvanceTime(kAttachAsChildTime);
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());
        VerifyOrQuit(TimerMilli::GetNow().GetValue() > 0xffff0000u);

        serverCtx.Initialize(leader);
        listenerCtx.Initialize(leader, serverCtx);

        listenSockAddr.Clear();
        listenSockAddr.SetPort(kServerPort);
        SuccessOrQuit(listenerCtx.mListener.Listen(listenSockAddr));

        clientCtx.Initialize(child);

        serverSockAddr.Clear();
        serverSockAddr.SetAddress(leader.Get<Mle::Mle>().GetMeshLocalEid());
        serverSockAddr.SetPort(kServerPort);
        SuccessOrQuit(clientCtx.mEndpoint.Connect(serverSockAddr, OT_TCP_CONNECT_NO_FAST_OPEN));

        nexus.AdvanceTime(1000);
        VerifyOrQuit(listenerCtx.mAcceptDone);
        VerifyOrQuit(serverCtx.mEstablished);
        VerifyOrQuit(clientCtx.mEstablished);
        VerifyOrQuit(!serverCtx.mDisconnected);
        VerifyOrQuit(!clientCtx.mDisconnected);

        ClearAllBytes(sendBuffer);
        sendBuffer.mData   = reinterpret_cast<const uint8_t *>(kBeforeMsg);
        sendBuffer.mLength = kBeforeLen;
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuffer, 0));

        nexus.AdvanceTime(1000);
        VerifyOrQuit(clientCtx.mSendDone);
        VerifyOrQuit(serverCtx.mReceivedLength == kBeforeLen);
        VerifyOrQuit(memcmp(serverCtx.mReceivedData, kBeforeMsg, kBeforeLen) == 0);
        VerifyOrQuit(TimerMilli::GetNow().GetValue() > 0xffff0000u);

        nexus.AdvanceTime(10000);
        VerifyOrQuit(TimerMilli::GetNow().GetValue() < 0x00010000u);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());
        VerifyOrQuit(!serverCtx.mDisconnected);
        VerifyOrQuit(!clientCtx.mDisconnected);
        VerifyOrQuit(!serverCtx.mEndpoint.IsClosed());
        VerifyOrQuit(!clientCtx.mEndpoint.IsClosed());

        clientCtx.mSendDone = false;
        ClearAllBytes(sendBuffer);
        sendBuffer.mData   = reinterpret_cast<const uint8_t *>(kAfterMsg);
        sendBuffer.mLength = kAfterLen;
        SuccessOrQuit(clientCtx.mEndpoint.SendByReference(sendBuffer, 0));

        nexus.AdvanceTime(1000);
        VerifyOrQuit(clientCtx.mSendDone);
        VerifyOrQuit(serverCtx.mReceivedLength == (kBeforeLen + kAfterLen));
        VerifyOrQuit(memcmp(&serverCtx.mReceivedData[kBeforeLen], kAfterMsg, kAfterLen) == 0);

        serverCtx.mSendDone = false;
        ClearAllBytes(sendBuffer);
        sendBuffer.mData   = reinterpret_cast<const uint8_t *>(kAfterReply);
        sendBuffer.mLength = kAfterReplyLen;
        SuccessOrQuit(serverCtx.mEndpoint.SendByReference(sendBuffer, 0));

        nexus.AdvanceTime(1000);
        VerifyOrQuit(serverCtx.mSendDone);
        VerifyOrQuit(clientCtx.mReceivedLength == kAfterReplyLen);
        VerifyOrQuit(memcmp(clientCtx.mReceivedData, kAfterReply, kAfterReplyLen) == 0);

        nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());
        nexus.SendAndVerifyEchoRequest(leader, child.Get<Mle::Mle>().GetMeshLocalEid());

        SuccessOrQuit(serverCtx.mEndpoint.Deinitialize());
        SuccessOrQuit(clientCtx.mEndpoint.Deinitialize());
        SuccessOrQuit(listenerCtx.mListener.Deinitialize());
    }
#endif // OPENTHREAD_CONFIG_TCP_ENABLE
}

static void TestFadingModelWithStartTimeUs(void)
{
    static constexpr uint64_t kMaxUint32 = NumericLimits<uint32_t>::kMax;
    static constexpr uint64_t kStartUs   = (kMaxUint32 - 5000ULL) * 1000ULL;
    static constexpr uint64_t kTestSeed  = 0x123456789abcdef0ULL;

    Core    nexus;
    int16_t refRssiAtStart;
    int16_t refRssiAfterOneMs;

    Log("---------------------------------------------------------------------------------------");
    Log("TestFadingModelWithStartTimeUs");

    nexus.SetRandomSeed(kTestSeed);
    nexus.GetRadioModel().SetPreset(RadioModel::kMidisc);

    {
        Node &txNode = nexus.CreateNode();
        Node &rxNode = nexus.CreateNode();

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        txNode.SetRadioRange(500.0f);
        rxNode.SetPosition(100.0f, 0.0f, 0.0f);
        rxNode.SetRadioRange(500.0f);

        refRssiAtStart = nexus.GetRadioModel().ComputeRssi(txNode, rxNode);
        VerifyOrQuit(refRssiAtStart != RadioModel::kRssiOutOfRange);
        VerifyOrQuit((refRssiAtStart >= -127) && (refRssiAtStart <= 0));

        nexus.AdvanceTime(1);
        refRssiAfterOneMs = nexus.GetRadioModel().ComputeRssi(txNode, rxNode);
        VerifyOrQuit(refRssiAfterOneMs == refRssiAtStart);
    }

    nexus.Reset();
    nexus.SetRandomSeed(kTestSeed);
    nexus.GetRadioModel().SetPreset(RadioModel::kMidisc);
    SuccessOrQuit(nexus.SetStartTimeUs(kStartUs));

    {
        Node   &txNode = nexus.CreateNode();
        Node   &rxNode = nexus.CreateNode();
        int16_t rssi;
        double  chRssi;

        txNode.SetPosition(0.0f, 0.0f, 0.0f);
        txNode.SetRadioRange(500.0f);
        rxNode.SetPosition(100.0f, 0.0f, 0.0f);
        rxNode.SetRadioRange(500.0f);

        rssi   = nexus.GetRadioModel().ComputeRssi(txNode, rxNode);
        chRssi = nexus.GetRadioModel().SampleChannelRssi(rxNode, 11, nexus);
        VerifyOrQuit(rssi == refRssiAtStart);
        VerifyOrQuit(std::isfinite(chRssi));

        nexus.AdvanceTime(1);
        rssi   = nexus.GetRadioModel().ComputeRssi(txNode, rxNode);
        chRssi = nexus.GetRadioModel().SampleChannelRssi(rxNode, 11, nexus);
        VerifyOrQuit(rssi == refRssiAfterOneMs);
        VerifyOrQuit(std::isfinite(chRssi));

        for (uint32_t step = 0; step < 20; step++)
        {
            nexus.AdvanceTime(30000);
            rssi   = nexus.GetRadioModel().ComputeRssi(txNode, rxNode);
            chRssi = nexus.GetRadioModel().SampleChannelRssi(rxNode, 11, nexus);
            VerifyOrQuit(rssi != RadioModel::kRssiOutOfRange);
            VerifyOrQuit((rssi >= -127) && (rssi <= 0));
            VerifyOrQuit(std::isfinite(chRssi));
        }

        VerifyOrQuit(TimerMilli::GetNow().GetValue() < 0x00100000u);
    }

    {
        FadingModel         fading(kTestSeed);
        FadingModel::Params params = RadioModel::Params::FromPreset(RadioModel::kMidisc).GetFadingParams();
        Position            src{0.0, 0.0, 0.0};
        Position            dst{100.0, 0.0, 0.0};
        double              fadeStart;
        double              fadeAfterOneMs;

        fading.AdvanceTime(kStartUs);
        fadeStart = fading.ComputeFadingDb(src, dst, params);
        VerifyOrQuit(std::isfinite(fadeStart));

        fading.AdvanceTime(kStartUs + 1000ULL);
        fadeAfterOneMs = fading.ComputeFadingDb(src, dst, params);
        VerifyOrQuit(fadeAfterOneMs == fadeStart);
    }
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestSchedulerBasicOrderingAndFifo();
    ot::Nexus::TestSchedulerCancelAndClear();
    ot::Nexus::TestSchedulerRescheduleAndPastTimestamp();
    ot::Nexus::TestAlarmsAndResets();
    ot::Nexus::TestSetStartTimeUsApi();
    ot::Nexus::TestTimerMicroWraparound();
    ot::Nexus::TestTimerMilliWraparound();
    ot::Nexus::TestFadingModelWithStartTimeUs();
    ot::Nexus::TestAdvanceTimeUs();
    ot::Nexus::TestMultiNodeNetwork();
    printf("All tests passed\n");
    return 0;
}
