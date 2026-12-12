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

#include <stdio.h>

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

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestSchedulerBasicOrderingAndFifo();
    ot::Nexus::TestSchedulerCancelAndClear();
    ot::Nexus::TestSchedulerRescheduleAndPastTimestamp();
    ot::Nexus::TestAlarmsAndResets();
    ot::Nexus::TestMultiNodeNetwork();
    printf("All tests passed\n");
    return 0;
}
