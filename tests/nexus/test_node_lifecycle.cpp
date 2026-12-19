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

#include <algorithm>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
#include <unistd.h>
#endif

#include <openthread/platform/alarm-micro.h>
#include <openthread/platform/alarm-milli.h>
#include <openthread/platform/logging.h>
#include <openthread/platform/radio.h>
#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
#include <openthread/platform/trel.h>
#endif
#include <openthread/tasklet.h>

#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "platform/nexus_observer.hpp"
#include "thread/child_table.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormTime           = 13 * 1000;
static constexpr uint32_t kAttachAsChildTime  = 5 * 1000;
static constexpr uint32_t kAttachToRouterTime = 200 * 1000;
static constexpr uint32_t kChildTimeoutSec    = 10;
static constexpr uint32_t kChildExpireTime    = (kChildTimeoutSec + 5) * 1000;
static constexpr uint16_t kInfraEchoId        = 0x4242;
static constexpr uint16_t kMaxNetworkKeys     = 16;
static constexpr uint16_t kMaxTestVars        = 128;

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

class TestObserver : public Observer
{
public:
    TestObserver(void)
        : mStateChangeCount(0)
        , mLinkUpdateCount(0)
        , mPacketEventCount(0)
        , mClearEventsCount(0)
        , mLastStateChangedNodeId(kInvalidNodeId)
    {
    }

    void OnNodeStateChanged(Node *aNode) override
    {
        mStateChangeCount++;
        mLastStateChangedNodeId = (aNode != nullptr) ? aNode->GetId() : kInvalidNodeId;
    }

    void OnLinkUpdate(uint32_t aSrcId, uint32_t aDstId, bool aIsActive) override
    {
        OT_UNUSED_VARIABLE(aSrcId);
        OT_UNUSED_VARIABLE(aDstId);
        OT_UNUSED_VARIABLE(aIsActive);

        mLinkUpdateCount++;
    }

    void OnPacketEvent(const PacketEvent &aEvent) override
    {
        OT_UNUSED_VARIABLE(aEvent);

        mPacketEventCount++;
    }

    void OnClearEvents(void) override { mClearEventsCount++; }

    void OnHeartbeat(uint64_t aTimestampUs) override { OT_UNUSED_VARIABLE(aTimestampUs); }

    void DumpState(void) override {}

    bool IsConnected(void) const override { return true; }

    uint32_t mStateChangeCount;
    uint32_t mLinkUpdateCount;
    uint32_t mPacketEventCount;
    uint32_t mClearEventsCount;
    uint32_t mLastStateChangedNodeId;
};

class LogObserver : public TestObserver
{
public:
    struct Entry
    {
        uint32_t    mNodeId;
        otLogLevel  mLogLevel;
        std::string mLogLine;
    };

    LogObserver(void)
        : mReentrantInstance(nullptr)
        , mObserverToRemove(nullptr)
    {
    }

    void OnLogOutput(uint32_t aNodeId, otLogLevel aLogLevel, const char *aLogLine) override
    {
        mEntries.push_back(Entry{aNodeId, aLogLevel, aLogLine});

        if (mReentrantInstance != nullptr)
        {
            otInstance *instance = mReentrantInstance;

            mReentrantInstance = nullptr;
            otPlatLogOutput(instance, OT_LOG_LEVEL_WARN, "reentrant-log-line");
        }

        if (mObserverToRemove != nullptr)
        {
            Observer *observerToRemove = mObserverToRemove;

            mObserverToRemove = nullptr;
            Core::Get().RemoveObserver(*observerToRemove);
        }
    }

    std::vector<Entry> mEntries;
    otInstance        *mReentrantInstance;
    Observer          *mObserverToRemove;
};

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
class StdoutCapture
{
public:
    StdoutCapture(void)
        : mTempFile(nullptr)
        , mSavedStdoutFd(-1)
    {
    }

    ~StdoutCapture(void) { Stop(); }

    void Start(void)
    {
        int tempFd;

        VerifyOrQuit(mTempFile == nullptr);
        VerifyOrQuit(fflush(stdout) == 0);

        mTempFile = tmpfile();
        VerifyOrQuit(mTempFile != nullptr);

        tempFd = fileno(mTempFile);
        VerifyOrQuit(tempFd >= 0);

        mSavedStdoutFd = dup(STDOUT_FILENO);
        VerifyOrQuit(mSavedStdoutFd >= 0);
        VerifyOrQuit(dup2(tempFd, STDOUT_FILENO) >= 0);
    }

    void Stop(std::string *aOutput = nullptr)
    {
        VerifyOrExit(mTempFile != nullptr);

        VerifyOrQuit(fflush(stdout) == 0);
        VerifyOrQuit(dup2(mSavedStdoutFd, STDOUT_FILENO) >= 0);
        VerifyOrQuit(close(mSavedStdoutFd) == 0);
        mSavedStdoutFd = -1;

        if (aOutput != nullptr)
        {
            char   buffer[256];
            size_t bytesRead;

            aOutput->clear();
            rewind(mTempFile);

            while ((bytesRead = fread(buffer, 1, sizeof(buffer), mTempFile)) > 0)
            {
                aOutput->append(buffer, bytesRead);
            }

            VerifyOrQuit(ferror(mTempFile) == 0);
        }

        VerifyOrQuit(fclose(mTempFile) == 0);
        mTempFile = nullptr;

    exit:
        return;
    }

private:
    FILE *mTempFile;
    int   mSavedStdoutFd;
};
#endif // !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))

#ifndef __EMSCRIPTEN__
class TempFile
{
public:
    TempFile(void)
    {
#if defined(__unix__) || defined(__APPLE__)
        static constexpr char kTemplate[] = "/tmp/nexus_test_lifecycle_XXXXXX";

        int fd;

        memcpy(mPath, kTemplate, sizeof(kTemplate));
        fd = mkstemp(mPath);
        VerifyOrQuit(fd >= 0);
        VerifyOrQuit(close(fd) == 0);
#else
        snprintf(mPath, sizeof(mPath), "nexus_test_lifecycle.pcapng");
#endif
    }

    ~TempFile(void) { IgnoreReturnValue(remove(mPath)); }

    const char *GetPath(void) const { return mPath; }

private:
    char mPath[64];
};
#endif // !__EMSCRIPTEN__

static void EnableTrelMdnsIfNeeded(Node &aNode)
{
#if !OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE && OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
    SuccessOrQuit(aNode.Get<Dns::Multicast::Core>().SetEnabled(true, 1));
#else
    OT_UNUSED_VARIABLE(aNode);
#endif
}

static void HandleCounterMilliTimer(Timer &aTimer)
{
    uint32_t *count = static_cast<uint32_t *>(static_cast<TimerMilliContext &>(aTimer).GetContext());

    (*count)++;
}

static void HandleCounterMicroTimer(Timer &aTimer)
{
    uint32_t *count = static_cast<uint32_t *>(static_cast<TestTimerMicro &>(aTimer).GetContext());

    (*count)++;
}

static void HandleCounterTasklet(Tasklet &aTasklet)
{
    uint32_t *count = static_cast<uint32_t *>(static_cast<TaskletContext &>(aTasklet).GetContext());

    (*count)++;
}

static void HandleInfraEchoReply(void *aContext, const Ip6::Address &aSource, uint16_t aId, uint16_t aSequence)
{
    OT_UNUSED_VARIABLE(aSource);
    OT_UNUSED_VARIABLE(aSequence);

    if (aId == kInfraEchoId)
    {
        (*static_cast<uint32_t *>(aContext))++;
    }
}

static bool SpatialIndexContains(const Core &aCore, uint32_t aNodeId)
{
    std::vector<uint32_t> result;

    aCore.GetSpatialIndex().QueryRadius(Position{0.0, 0.0, 0.0}, -1.0, result);
    return std::find(result.begin(), result.end(), aNodeId) != result.end();
}

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
static void PrepareScheduledUnicastFrame(Node             &aNode,
                                         uint8_t           aChannel,
                                         Mac::PanId        aPanId,
                                         Mac::ShortAddress aSrcAddr,
                                         Mac::ShortAddress aDstAddr,
                                         uint8_t           aDsn)
{
    Mac::TxFrame                &txFrame = aNode.Get<ot::Radio::Radio>().GetScheduledTxFrame();
    Mac::TxFrame::BuildInfo      buildInfo;
    Mac::TxFrame::PayloadBuilder payloadBuilder;
    Mac::TxFrame::ParseInfo      frameInfo;

    buildInfo.mType    = Mac::Frame::kTypeData;
    buildInfo.mVersion = Mac::Frame::kVersion2006;
    buildInfo.mAddrs.mSource.SetShort(aSrcAddr);
    buildInfo.mAddrs.mDestination.SetShort(aDstAddr);
    buildInfo.mPanIds.SetBothSourceDestination(aPanId);

    txFrame.PrepareHeaders(buildInfo, payloadBuilder);
    SuccessOrQuit(payloadBuilder.AppendUint8(0x42));
    txFrame.FinishPayload(payloadBuilder);
    txFrame.SetAckRequest(false);

    SuccessOrQuit(frameInfo.ParseFrom(txFrame, Mac::Frame::kParseAddrFields));
    frameInfo.WriteSequenceNum(aDsn);

    txFrame.SetChannel(aChannel);
    txFrame.SetCsmaCaEnabled(false);
    txFrame.SetIsHeaderUpdated(true);
    txFrame.SetIsSecurityProcessed(true);
}

static void HandleExternalNodeRx(uint32_t                    aNodeId,
                                 const ExternalRadioRxFrame &aRxFrame,
                                 ExternalRadioAck           &aOutAck,
                                 void                       *aContext)
{
    OT_UNUSED_VARIABLE(aNodeId);
    OT_UNUSED_VARIABLE(aRxFrame);
    OT_UNUSED_VARIABLE(aOutAck);

    (*static_cast<uint32_t *>(aContext))++;
}
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

static void TestRemoveNode(void)
{
    Core            nexus;
    uint32_t        victimId;
    uint32_t        maxIdBeforeRemove;
    Mac::ExtAddress victimExtAddr;
    uint32_t        milliCount   = 0;
    uint32_t        microCount   = 0;
    uint32_t        taskletCount = 0;

    Log("---------------------------------------------------------------------------------------");
    Log("TestRemoveNode");

    VerifyOrQuit(nexus.RemoveNode(0) == kErrorNotFound);
    VerifyOrQuit(nexus.RemoveNode(999) == kErrorNotFound);
    VerifyOrQuit(nexus.RemoveNode(kInvalidNodeId) == kErrorNotFound);

    {
        Node &leader = nexus.CreateNode();
        Node &router = nexus.CreateNode();
        Node &victim = nexus.CreateNode();
        Node &child  = nexus.CreateNode();

        leader.SetPosition(0.0f, 0.0f, 0.0f);
        router.SetPosition(5.0f, 0.0f, 0.0f);
        victim.SetPosition(10.0f, 5.0f, 1.0f);
        child.SetPosition(10.0f, 0.0f, 0.0f);

        EnableTrelMdnsIfNeeded(leader);
        EnableTrelMdnsIfNeeded(router);
        EnableTrelMdnsIfNeeded(victim);
        EnableTrelMdnsIfNeeded(child);

        nexus.AdvanceTime(0);

        leader.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        router.Join(leader);
        nexus.AdvanceTime(kAttachToRouterTime);
        VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

        victim.Join(router, Node::kAsMed);
        child.Join(router, Node::kAsMed);
        nexus.AdvanceTime(kAttachAsChildTime);
        VerifyOrQuit(victim.Get<Mle::Mle>().IsChild());
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

        nexus.SendAndVerifyEchoRequest(leader, victim.Get<Mle::Mle>().GetMeshLocalEid());
        nexus.SendAndVerifyEchoRequest(leader, child.Get<Mle::Mle>().GetMeshLocalEid());

        victimId          = victim.GetId();
        maxIdBeforeRemove = child.GetId();
        victimExtAddr     = victim.Get<Mac::Mac>().GetExtAddress();

        VerifyOrQuit(nexus.FindNodeById(victimId) == &victim);
        VerifyOrQuit(nexus.FindNodeByExtAddress(victimExtAddr) == &victim);
        VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 4);
        VerifyOrQuit(SpatialIndexContains(nexus, victimId));

        {
            TimerMilliContext milliTimer(victim.GetInstance(), HandleCounterMilliTimer, &milliCount);
            TestTimerMicro    microTimer(victim.GetInstance(), HandleCounterMicroTimer, &microCount);
            TaskletContext    tasklet(victim.GetInstance(), HandleCounterTasklet, &taskletCount);
            Ip6::Prefix       raPrefix;

            SuccessOrQuit(raPrefix.FromString("2001:db8:1::/64"));
            victim.mInfraIf.StartRouterAdvertisement(raPrefix);

            milliTimer.Start(5);
            microTimer.Start(2500);
            tasklet.Post();
            victim.mInfraIf.SendEchoRequest(victim.mInfraIf.GetLinkLocalAddress(),
                                            leader.mInfraIf.GetLinkLocalAddress(), kInfraEchoId, 8);

            VerifyOrQuit(victim.mAlarmMilli.mScheduled);
            VerifyOrQuit(victim.mAlarmMilli.mEventId != Scheduler::kInvalidEventId);
            VerifyOrQuit(victim.mAlarmMicro.mScheduled);
            VerifyOrQuit(victim.mAlarmMicro.mEventId != Scheduler::kInvalidEventId);
            VerifyOrQuit(victim.mPendingTasklet);

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
            VerifyOrQuit(victim.Get<ot::Radio::Radio>().IsEnabled());
            SuccessOrQuit(victim.Get<ot::Radio::Radio>().ScheduleTx(nexus.GetNowMicro64() + 3000));
            VerifyOrQuit(victim.mRadio.mScheduledTxPending);
            VerifyOrQuit(victim.mRadio.mScheduledTxEventId != Scheduler::kInvalidEventId);
            SuccessOrQuit(otPlatRadioEnergyScan(&victim.GetInstance(), 11, 50));
            VerifyOrQuit(victim.mRadio.mEnergyScanning);
            VerifyOrQuit(victim.mRadio.mEnergyScanEventId != Scheduler::kInvalidEventId);
#endif

            SuccessOrQuit(nexus.RemoveNode(victimId));

            VerifyOrQuit(nexus.RemoveNode(victimId) == kErrorNotFound);
            VerifyOrQuit(nexus.FindNodeById(victimId) == nullptr);
            VerifyOrQuit(nexus.FindNodeByExtAddress(victimExtAddr) == nullptr);
            VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 3);
            VerifyOrQuit(!SpatialIndexContains(nexus, victimId));

            nexus.AdvanceTime(5000);
            VerifyOrQuit(leader.mInfraIf.FindAddress(raPrefix) == nullptr);
            VerifyOrQuit(milliCount == 0);
            VerifyOrQuit(microCount == 0);
            VerifyOrQuit(taskletCount == 0);
        }

        VerifyOrQuit(nexus.FindNodeById(leader.GetId()) == &leader);
        VerifyOrQuit(nexus.FindNodeById(router.GetId()) == &router);
        VerifyOrQuit(nexus.FindNodeById(child.GetId()) == &child);
        VerifyOrQuit(SpatialIndexContains(nexus, leader.GetId()));
        VerifyOrQuit(SpatialIndexContains(nexus, router.GetId()));
        VerifyOrQuit(SpatialIndexContains(nexus, child.GetId()));

        nexus.SendAndVerifyEchoRequest(leader, router.Get<Mle::Mle>().GetMeshLocalEid());
        nexus.SendAndVerifyEchoRequest(leader, child.Get<Mle::Mle>().GetMeshLocalEid());
        nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());

        {
            Node &replacement = nexus.CreateNode();

            VerifyOrQuit(replacement.GetId() == maxIdBeforeRemove + 1);
            VerifyOrQuit(nexus.FindNodeById(replacement.GetId()) == &replacement);
            VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 4);
        }
    }
}

static void TestSetNodePowered(void)
{
    static constexpr float kRouterX     = 12.5f;
    static constexpr float kRouterY     = -4.25f;
    static constexpr float kRouterZ     = 3.75f;
    static constexpr float kRouterRange = 120.0f;

    Core                   nexus;
    TestObserver           observer;
    uint32_t               routerId;
    uint32_t               childId;
    uint32_t               milliCount      = 0;
    uint32_t               microCount      = 0;
    uint32_t               taskletCount    = 0;
    uint32_t               infraReplyCount = 0;
    uint32_t               obsCountBefore;
    Mac::ExtAddress        childExtAddr;
    Ip6::Address           routerEid;
    Ip6::Address           childEid;
    MeshCoP::Dataset::Info savedRouterDataset;
    MeshCoP::Dataset::Info savedChildDataset;
    MeshCoP::Dataset::Info restoredDataset;

    Log("---------------------------------------------------------------------------------------");
    Log("TestSetNodePowered");

    VerifyOrQuit(nexus.SetNodePowered(0, false) == kErrorNotFound);
    VerifyOrQuit(nexus.SetNodePowered(kInvalidNodeId, true) == kErrorNotFound);

    nexus.AddObserver(observer);

    {
        Node &leader = nexus.CreateNode();
        Node &router = nexus.CreateNode();
        Node &child  = nexus.CreateNode();

        leader.SetName("Leader");
        router.SetName("RouterNode");
        child.SetName("ChildNode");

        leader.SetPosition(0.0f, 0.0f, 0.0f);
        router.SetPosition(kRouterX, kRouterY, kRouterZ);
        router.SetRadioRange(kRouterRange);
        child.SetPosition(5.0f, 0.0f, 0.0f);

        VerifyOrQuit(leader.IsPowered());
        VerifyOrQuit(router.IsPowered());
        VerifyOrQuit(child.IsPowered());

        EnableTrelMdnsIfNeeded(leader);
        EnableTrelMdnsIfNeeded(router);
        EnableTrelMdnsIfNeeded(child);

        nexus.AdvanceTime(0);

        leader.Form();
        nexus.AdvanceTime(kFormTime);
        VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

        router.Join(leader);
        nexus.AdvanceTime(kAttachToRouterTime);
        VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

        child.Get<Mle::Mle>().SetTimeout(kChildTimeoutSec);
        child.Join(leader, Node::kAsMed);
        nexus.AdvanceTime(kAttachAsChildTime);
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

        routerId     = router.GetId();
        childId      = child.GetId();
        childExtAddr = child.Get<Mac::Mac>().GetExtAddress();
        routerEid    = router.Get<Mle::Mle>().GetMeshLocalEid();
        childEid     = child.Get<Mle::Mle>().GetMeshLocalEid();

        SuccessOrQuit(router.Get<MeshCoP::ActiveDatasetManager>().Read(savedRouterDataset));
        SuccessOrQuit(child.Get<MeshCoP::ActiveDatasetManager>().Read(savedChildDataset));

        nexus.SendAndVerifyEchoRequest(leader, routerEid);
        nexus.SendAndVerifyEchoRequest(leader, childEid);

        leader.mInfraIf.SetEchoReplyHandler(HandleInfraEchoReply, &infraReplyCount);
        leader.mInfraIf.SendEchoRequest(leader.mInfraIf.GetLinkLocalAddress(), router.mInfraIf.GetLinkLocalAddress(),
                                        kInfraEchoId, 8);
        nexus.AdvanceTime(100);
        VerifyOrQuit(infraReplyCount == 1);

        obsCountBefore = observer.mStateChangeCount;
        SuccessOrQuit(nexus.SetNodePowered(routerId, true));
        VerifyOrQuit(router.IsPowered());
        VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());
        VerifyOrQuit(observer.mStateChangeCount == obsCountBefore);

        {
            TimerMilliContext milliTimer(router.GetInstance(), HandleCounterMilliTimer, &milliCount);
            TestTimerMicro    microTimer(router.GetInstance(), HandleCounterMicroTimer, &microCount);
            TaskletContext    tasklet(router.GetInstance(), HandleCounterTasklet, &taskletCount);
            Ip6::Prefix       raPrefix;

            SuccessOrQuit(raPrefix.FromString("2001:db8:2::/64"));
            router.mInfraIf.StartRouterAdvertisement(raPrefix);

            milliTimer.Start(5);
            microTimer.Start(2500);
            tasklet.Post();
            router.mInfraIf.SendEchoRequest(router.mInfraIf.GetLinkLocalAddress(),
                                            leader.mInfraIf.GetLinkLocalAddress(), kInfraEchoId, 8);

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
            SuccessOrQuit(router.Get<ot::Radio::Radio>().ScheduleTx(nexus.GetNowMicro64() + 3000));
            VerifyOrQuit(router.mRadio.mScheduledTxPending);
            VerifyOrQuit(router.mRadio.mScheduledTxEventId != Scheduler::kInvalidEventId);
            SuccessOrQuit(otPlatRadioEnergyScan(&router.GetInstance(), 11, 50));
            VerifyOrQuit(router.mRadio.mEnergyScanning);
            VerifyOrQuit(router.mRadio.mEnergyScanEventId != Scheduler::kInvalidEventId);
#endif

            obsCountBefore = observer.mStateChangeCount;
            SuccessOrQuit(nexus.SetNodePowered(routerId, false));

            VerifyOrQuit(!router.IsPowered());
            VerifyOrQuit(router.mRadio.mState == Radio::kStateDisabled);
            VerifyOrQuit(!router.mAlarmMilli.mScheduled);
            VerifyOrQuit(router.mAlarmMilli.mEventId == Scheduler::kInvalidEventId);
            VerifyOrQuit(!router.mAlarmMicro.mScheduled);
            VerifyOrQuit(router.mAlarmMicro.mEventId == Scheduler::kInvalidEventId);
            VerifyOrQuit(!router.mRadio.mScheduledTxPending);
            VerifyOrQuit(router.mRadio.mScheduledTxEventId == Scheduler::kInvalidEventId);
            VerifyOrQuit(!router.mRadio.mEnergyScanning);
            VerifyOrQuit(router.mRadio.mEnergyScanEventId == Scheduler::kInvalidEventId);
            VerifyOrQuit(!router.mPendingTasklet);
            VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());
            VerifyOrQuit(observer.mStateChangeCount == obsCountBefore + 1);
            VerifyOrQuit(observer.mLastStateChangedNodeId == routerId);

            obsCountBefore = observer.mStateChangeCount;
            SuccessOrQuit(nexus.SetNodePowered(routerId, false));
            VerifyOrQuit(!router.IsPowered());
            VerifyOrQuit(observer.mStateChangeCount == obsCountBefore);

            nexus.SetNodeEnabled(routerId, true);
            nexus.SetNodeEnabled(routerId, false);
            VerifyOrQuit(!router.IsPowered());
            VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

            otPlatAlarmMilliStartAt(&router.GetInstance(), nexus.GetNow().GetValue(), 10);
            VerifyOrQuit(!router.mAlarmMilli.mScheduled);
            VerifyOrQuit(router.mAlarmMilli.mEventId == Scheduler::kInvalidEventId);

            otPlatAlarmMicroStartAt(&router.GetInstance(), nexus.GetNowMicro().GetValue(), 1000);
            VerifyOrQuit(!router.mAlarmMicro.mScheduled);
            VerifyOrQuit(router.mAlarmMicro.mEventId == Scheduler::kInvalidEventId);

            otTaskletsSignalPending(&router.GetInstance());
            VerifyOrQuit(!router.mPendingTasklet);

            VerifyOrQuit(otPlatRadioEnable(&router.GetInstance()) == kErrorFailed);
            VerifyOrQuit(router.mRadio.mState == Radio::kStateDisabled);

            VerifyOrQuit(otPlatRadioTransmit(&router.GetInstance(), otPlatRadioGetTransmitBuffer(
                                                                        &router.GetInstance())) == kErrorInvalidState);

            VerifyOrQuit(otPlatRadioScheduleTx(&router.GetInstance(), nexus.GetNowMicro64() + 5000) ==
                         kErrorInvalidState);
            VerifyOrQuit(!router.mRadio.mScheduledTxPending);
            VerifyOrQuit(router.mRadio.mScheduledTxEventId == Scheduler::kInvalidEventId);

            VerifyOrQuit(otPlatRadioGetRssi(&router.GetInstance()) == OT_RADIO_RSSI_INVALID);
            VerifyOrQuit(otPlatRadioEnergyScan(&router.GetInstance(), 11, 50) == kErrorInvalidState);
            VerifyOrQuit(!router.mRadio.mEnergyScanning);
            VerifyOrQuit(router.mRadio.mEnergyScanEventId == Scheduler::kInvalidEventId);

#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
            {
                static const uint8_t kDummyPayload[] = {0x01, 0x02, 0x03, 0x04};
                uint64_t             prevTxPackets   = router.mTrel.mCounters.mTxPackets;
                Ip6::SockAddr        destSockAddr;

                leader.GetTrelSockAddr(destSockAddr);
                otPlatTrelSend(&router.GetInstance(), kDummyPayload, sizeof(kDummyPayload), &destSockAddr);
                VerifyOrQuit(router.mTrel.mCounters.mTxPackets == prevTxPackets);
            }
#endif

            leader.mInfraIf.SendEchoRequest(leader.mInfraIf.GetLinkLocalAddress(),
                                            router.mInfraIf.GetLinkLocalAddress(), kInfraEchoId, 8);
            router.mInfraIf.SendEchoRequest(router.mInfraIf.GetLinkLocalAddress(),
                                            leader.mInfraIf.GetLinkLocalAddress(), kInfraEchoId, 8);
            nexus.AdvanceTime(100);
            VerifyOrQuit(infraReplyCount == 1);

            nexus.SendAndVerifyNoEchoResponse(leader, routerEid);

            SuccessOrQuit(nexus.SetNodePowered(childId, false));
            VerifyOrQuit(!child.IsPowered());
            VerifyOrQuit(leader.Get<ChildTable>().FindChild(childExtAddr, Child::kInStateValid) != nullptr);

            nexus.SendAndVerifyNoEchoResponse(leader, childEid);

            nexus.AdvanceTime(kChildExpireTime);
            VerifyOrQuit(leader.Get<ChildTable>().FindChild(childExtAddr, Child::kInStateValid) == nullptr);
            VerifyOrQuit(leader.mInfraIf.FindAddress(raPrefix) == nullptr);
            VerifyOrQuit(milliCount == 0);
            VerifyOrQuit(microCount == 0);
            VerifyOrQuit(taskletCount == 0);

            obsCountBefore = observer.mStateChangeCount;
            SuccessOrQuit(nexus.SetNodePowered(routerId, true));
        }

        VerifyOrQuit(router.IsPowered());
        VerifyOrQuit(router.GetId() == routerId);
        VerifyOrQuit(StringMatch(router.GetName(), "RouterNode"));
        VerifyOrQuit(router.GetPositionX() == kRouterX);
        VerifyOrQuit(router.GetPositionY() == kRouterY);
        VerifyOrQuit(router.GetPositionZ() == kRouterZ);
        VerifyOrQuit(router.GetRadioRange() == kRouterRange);
        VerifyOrQuit(router.Get<Mle::Mle>().GetRole() == Mle::kRoleDisabled);
        VerifyOrQuit(observer.mStateChangeCount > obsCountBefore);

        SuccessOrQuit(router.Get<MeshCoP::ActiveDatasetManager>().Read(restoredDataset));
        VerifyOrQuit(restoredDataset.Get<MeshCoP::Dataset::kPanId>() ==
                     savedRouterDataset.Get<MeshCoP::Dataset::kPanId>());
        VerifyOrQuit(restoredDataset.Get<MeshCoP::Dataset::kNetworkKey>() ==
                     savedRouterDataset.Get<MeshCoP::Dataset::kNetworkKey>());

        SuccessOrQuit(nexus.SetNodePowered(childId, true));
        VerifyOrQuit(child.IsPowered());
        VerifyOrQuit(child.Get<Mle::Mle>().GetRole() == Mle::kRoleDisabled);
        SuccessOrQuit(child.Get<MeshCoP::ActiveDatasetManager>().Read(restoredDataset));
        VerifyOrQuit(restoredDataset.Get<MeshCoP::Dataset::kPanId>() ==
                     savedChildDataset.Get<MeshCoP::Dataset::kPanId>());
        VerifyOrQuit(restoredDataset.Get<MeshCoP::Dataset::kNetworkKey>() ==
                     savedChildDataset.Get<MeshCoP::Dataset::kNetworkKey>());

        EnableTrelMdnsIfNeeded(router);
        EnableTrelMdnsIfNeeded(child);

        obsCountBefore = observer.mStateChangeCount;
        router.Get<ThreadNetif>().Up();
        SuccessOrQuit(router.Get<Mle::Mle>().Start());
        child.Get<ThreadNetif>().Up();
        SuccessOrQuit(child.Get<Mle::Mle>().Start());

        nexus.AdvanceTime(kAttachToRouterTime);
        VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());
        VerifyOrQuit(observer.mStateChangeCount > obsCountBefore);

        nexus.SendAndVerifyEchoRequest(leader, router.Get<Mle::Mle>().GetMeshLocalEid());
        nexus.SendAndVerifyEchoRequest(leader, child.Get<Mle::Mle>().GetMeshLocalEid());

        leader.mInfraIf.SetEchoReplyHandler(nullptr, nullptr);

        nexus.SetNodeEnabled(childId, false);
        VerifyOrQuit(child.IsPowered());
        VerifyOrQuit(child.Get<Mle::Mle>().GetRole() == Mle::kRoleDisabled);

        nexus.SetNodeEnabled(childId, true);
        nexus.AdvanceTime(kAttachAsChildTime);
        VerifyOrQuit(child.IsPowered());
        VerifyOrQuit(child.Get<Mle::Mle>().IsChild());
        nexus.SendAndVerifyEchoRequest(leader, child.Get<Mle::Mle>().GetMeshLocalEid());
    }

    nexus.RemoveObserver(observer);
}

static void TestCoreReset(void)
{
    static constexpr uint64_t kSeed   = 0x123456789abcdef0ULL;
    static constexpr uint8_t  kCycles = 2;

    Core         nexus;
    TestObserver observer;
    uint64_t     firstPrng0;
    uint64_t     firstPrng1;
    uint32_t     expectedClearCount = 0;
#ifndef __EMSCRIPTEN__
    TempFile pcapFile;
#endif

    Log("---------------------------------------------------------------------------------------");
    Log("TestCoreReset");

    nexus.AddObserver(observer);
    nexus.SetRandomSeed(kSeed);
    firstPrng0 = nexus.GetPrng().NextU64();
    firstPrng1 = nexus.GetPrng().NextU64();

#ifndef __EMSCRIPTEN__
    SuccessOrQuit(nexus.StartPcap(pcapFile.GetPath()));
    VerifyOrQuit(nexus.IsPcapOpen());
#endif

    for (uint8_t cycle = 0; cycle < kCycles; cycle++)
    {
        uint32_t        milliCount = 0;
        uint64_t        nextUs     = 0;
        Mac::ExtAddress leaderExtAddr;
        Mac::ExtAddress childExtAddr;

        {
            Node &leader = nexus.CreateNode();
            Node &child  = nexus.CreateNode();

            VerifyOrQuit(leader.GetId() == 0);
            VerifyOrQuit(child.GetId() == 1);
#if OPENTHREAD_CONFIG_RADIO_LINK_TREL_ENABLE
            VerifyOrQuit(leader.mTrel.mUdpPort == Trel::kUdpPortStart);
            VerifyOrQuit(child.mTrel.mUdpPort == Trel::kUdpPortStart + 1);
#endif

            leader.SetPosition(0.0f, 0.0f, 0.0f);
            child.SetPosition(10.0f, 0.0f, 0.0f);

            EnableTrelMdnsIfNeeded(leader);
            EnableTrelMdnsIfNeeded(child);

            nexus.AdvanceTime(0);

            leader.Form();
            nexus.AdvanceTime(kFormTime);
            VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

            child.Join(leader, Node::kAsMed);
            nexus.AdvanceTime(kAttachAsChildTime);
            VerifyOrQuit(child.Get<Mle::Mle>().IsChild());

            nexus.SendAndVerifyEchoRequest(child, leader.Get<Mle::Mle>().GetMeshLocalEid());

            leaderExtAddr = leader.Get<Mac::Mac>().GetExtAddress();
            childExtAddr  = child.Get<Mac::Mac>().GetExtAddress();

            for (uint16_t i = 0; i < kMaxNetworkKeys; i++)
            {
                NetworkKey key;

                ClearAllBytes(key);
                key.m8[0] = static_cast<uint8_t>(i);
                key.m8[1] = cycle;
                nexus.AddNetworkKey(key);
            }

            for (uint16_t i = 0; i < kMaxTestVars; i++)
            {
                String<32> name;

                name.Append("var_%u", i);
                nexus.AddTestVar(name.AsCString(), i);
            }

            VerifyOrQuit(nexus.GetNowMicro64() > 0);
            VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 2);

            {
                TimerMilliContext timer(leader.GetInstance(), HandleCounterMilliTimer, &milliCount);

                timer.Start(5);
                VerifyOrQuit(nexus.GetScheduler().GetNextEventTimeUs(nextUs));

                nexus.Reset();
                expectedClearCount++;
            }
        }

        VerifyOrQuit(nexus.GetNodes().IsEmpty());
        VerifyOrQuit(nexus.FindNodeById(0) == nullptr);
        VerifyOrQuit(nexus.FindNodeById(1) == nullptr);
        VerifyOrQuit(nexus.FindNodeByExtAddress(leaderExtAddr) == nullptr);
        VerifyOrQuit(nexus.FindNodeByExtAddress(childExtAddr) == nullptr);
        VerifyOrQuit(nexus.GetSpatialIndex().GetSize() == 0);
        VerifyOrQuit(!nexus.GetScheduler().GetNextEventTimeUs(nextUs));
        VerifyOrQuit(nexus.GetNowMicro64() == 0);
        VerifyOrQuit(observer.mClearEventsCount == expectedClearCount);

        VerifyOrQuit(nexus.GetPrng().NextU64() == firstPrng0);
        VerifyOrQuit(nexus.GetPrng().NextU64() == firstPrng1);

#ifndef __EMSCRIPTEN__
        VerifyOrQuit(nexus.IsPcapOpen());
#endif

        nexus.AdvanceTime(20);
        VerifyOrQuit(milliCount == 0);

        nexus.Reset();
        expectedClearCount++;
        VerifyOrQuit(nexus.GetNowMicro64() == 0);
        VerifyOrQuit(observer.mClearEventsCount == expectedClearCount);
    }

#ifndef __EMSCRIPTEN__
    nexus.StopPcap();
    VerifyOrQuit(!nexus.IsPcapOpen());
#endif

    nexus.RemoveObserver(observer);
}

static void TestLogObserverAndStdoutToggle(void)
{
    {
        otInstance dummyInstance = {};
#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
        StdoutCapture capture;
        std::string   captured;
#endif

        VerifyOrQuit(Core::GetActive() == nullptr);

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
        capture.Start();
#endif
        otPlatLogOutput(nullptr, OT_LOG_LEVEL_INFO, "inactive-null-instance");
        otPlatLogOutput(&dummyInstance, OT_LOG_LEVEL_INFO, "inactive-core");
        Log("inactive-core-log");
#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
        capture.Stop(&captured);
        VerifyOrQuit(captured == "00:00:00.000 inactive-core-log\n");
#endif
    }

    {
        Core        nexus;
        LogObserver observer;
        LogObserver secondaryObserver;
        LogObserver thirdObserver;
#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
        StdoutCapture capture;
        std::string   captured;
#endif

        Log("---------------------------------------------------------------------------------------");
        Log("TestLogObserverAndStdoutToggle");

        VerifyOrQuit(Core::GetActive() == &nexus);
        VerifyOrQuit(nexus.IsLogToStdoutEnabled());

        nexus.AddObserver(observer);

        {
            Node &leader = nexus.CreateNode();
            Node &peer   = nexus.CreateNode();

            nexus.AdvanceTime(1234);

            otPlatLogOutput(nullptr, OT_LOG_LEVEL_INFO, "null-instance");
            otPlatLogOutput(&leader.GetInstance(), OT_LOG_LEVEL_INFO, nullptr);
            VerifyOrQuit(observer.mEntries.empty());

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Start();
#endif
            otPlatLogOutput(&leader.GetInstance(), OT_LOG_LEVEL_NOTE, "hello-stdout-on");
            Log("platform-stdout-on");
#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Stop(&captured);
            VerifyOrQuit(captured == "<000> 00:00:01.234 hello-stdout-on\n00:00:01.234 platform-stdout-on\n");
#endif

            VerifyOrQuit(observer.mEntries.size() == 1);
            VerifyOrQuit(observer.mEntries[0].mNodeId == leader.GetId());
            VerifyOrQuit(observer.mEntries[0].mLogLevel == OT_LOG_LEVEL_NOTE);
            VerifyOrQuit(observer.mEntries[0].mLogLine == "hello-stdout-on");

            nexus.SetLogToStdout(false);
            VerifyOrQuit(!nexus.IsLogToStdoutEnabled());

            {
#ifndef __EMSCRIPTEN__
                FILE       *savedLogFile = peer.mLogging.mLogFile;
                FILE       *tempLogFile  = tmpfile();
                std::string savedLog;
                char        buffer[128];
                size_t      bytesRead;

                VerifyOrQuit(tempLogFile != nullptr);
                peer.mLogging.mLogFile = tempLogFile;
#endif

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
                capture.Start();
#endif
                otPlatLogOutput(&peer.GetInstance(), OT_LOG_LEVEL_WARN, "hello-stdout-off");
                Log("platform-stdout-off");
#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
                capture.Stop(&captured);
                VerifyOrQuit(captured.empty());
#endif

#ifndef __EMSCRIPTEN__
                rewind(tempLogFile);

                while ((bytesRead = fread(buffer, 1, sizeof(buffer), tempLogFile)) > 0)
                {
                    savedLog.append(buffer, bytesRead);
                }

                VerifyOrQuit(ferror(tempLogFile) == 0);
                VerifyOrQuit(savedLog == "00:00:01.234 hello-stdout-off\r\n");

                peer.mLogging.mLogFile = savedLogFile;
                VerifyOrQuit(fclose(tempLogFile) == 0);
#endif
            }

            VerifyOrQuit(observer.mEntries.size() == 2);
            VerifyOrQuit(observer.mEntries[1].mNodeId == peer.GetId());
            VerifyOrQuit(observer.mEntries[1].mLogLevel == OT_LOG_LEVEL_WARN);
            VerifyOrQuit(observer.mEntries[1].mLogLine == "hello-stdout-off");

            nexus.AddObserver(secondaryObserver);
            secondaryObserver.mReentrantInstance = &leader.GetInstance();
            secondaryObserver.mObserverToRemove  = &secondaryObserver;

            otPlatLogOutput(&leader.GetInstance(), OT_LOG_LEVEL_CRIT, "outer-log");

            VerifyOrQuit(secondaryObserver.mEntries.size() == 1);
            VerifyOrQuit(secondaryObserver.mEntries[0].mNodeId == leader.GetId());
            VerifyOrQuit(secondaryObserver.mEntries[0].mLogLevel == OT_LOG_LEVEL_CRIT);
            VerifyOrQuit(secondaryObserver.mEntries[0].mLogLine == "outer-log");

            VerifyOrQuit(observer.mEntries.size() == 3);
            VerifyOrQuit(observer.mEntries[2].mNodeId == leader.GetId());
            VerifyOrQuit(observer.mEntries[2].mLogLevel == OT_LOG_LEVEL_CRIT);
            VerifyOrQuit(observer.mEntries[2].mLogLine == "outer-log");

            otPlatLogOutput(&leader.GetInstance(), OT_LOG_LEVEL_INFO, "after-removal");

            VerifyOrQuit(secondaryObserver.mEntries.size() == 1);
            VerifyOrQuit(observer.mEntries.size() == 4);
            VerifyOrQuit(observer.mEntries[3].mLogLine == "after-removal");

            nexus.RemoveObserver(observer);
            nexus.AddObserver(thirdObserver);
            nexus.AddObserver(observer);
            nexus.AddObserver(secondaryObserver);
            secondaryObserver.mObserverToRemove = &observer;

            otPlatLogOutput(&leader.GetInstance(), OT_LOG_LEVEL_WARN, "remove-next-observer");

            VerifyOrQuit(secondaryObserver.mEntries.size() == 2);
            VerifyOrQuit(secondaryObserver.mEntries[1].mLogLine == "remove-next-observer");
            VerifyOrQuit(observer.mEntries.size() == 4);
            VerifyOrQuit(thirdObserver.mEntries.size() == 1);
            VerifyOrQuit(thirdObserver.mEntries[0].mNodeId == leader.GetId());
            VerifyOrQuit(thirdObserver.mEntries[0].mLogLevel == OT_LOG_LEVEL_WARN);
            VerifyOrQuit(thirdObserver.mEntries[0].mLogLine == "remove-next-observer");

            nexus.RemoveObserver(secondaryObserver);
            nexus.RemoveObserver(thirdObserver);
            nexus.AddObserver(observer);

            observer.mEntries.clear();
            observer.mLinkUpdateCount = 0;
            SuccessOrQuit(leader.SetLogLevel(kLogLevelInfo));
            SuccessOrQuit(peer.SetLogLevel(kLogLevelInfo));
            leader.SetPosition(0.0f, 0.0f, 0.0f);
            peer.SetPosition(10.0f, 0.0f, 0.0f);
            EnableTrelMdnsIfNeeded(leader);
            EnableTrelMdnsIfNeeded(peer);

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Start();
#endif
            nexus.AdvanceTime(0);
            leader.Form();
            nexus.AdvanceTime(kFormTime);
            peer.Join(leader, Node::kAsMed);
            nexus.AdvanceTime(kAttachAsChildTime);
#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Stop(&captured);
            VerifyOrQuit(captured.empty());
#endif

            VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());
            VerifyOrQuit(peer.Get<Mle::Mle>().IsChild());
            VerifyOrQuit(observer.mLinkUpdateCount > 0);
            VerifyOrQuit(!observer.mEntries.empty());

            for (const LogObserver::Entry &entry : observer.mEntries)
            {
                VerifyOrQuit((entry.mNodeId == leader.GetId()) || (entry.mNodeId == peer.GetId()));
                VerifyOrQuit((entry.mLogLevel >= OT_LOG_LEVEL_CRIT) && (entry.mLogLevel <= OT_LOG_LEVEL_INFO));
                VerifyOrQuit(!entry.mLogLine.empty());
            }

            nexus.SetLogToStdout(true);
            VerifyOrQuit(nexus.IsLogToStdoutEnabled());

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Start();
#endif
            otPlatLogOutput(&peer.GetInstance(), OT_LOG_LEVEL_INFO, "stdout-restored");
            Log("platform-stdout-restored");
#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Stop(&captured);
            VerifyOrQuit(captured.find("<001> ") == 0);
            VerifyOrQuit(captured.find("stdout-restored\n") != std::string::npos);
            VerifyOrQuit(captured.find("platform-stdout-restored\n") != std::string::npos);
#endif
        }

        nexus.SetLogToStdout(false);
        nexus.Reset();
        VerifyOrQuit(!nexus.IsLogToStdoutEnabled());

        {
            Node &postResetNode = nexus.CreateNode();

            observer.mEntries.clear();

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Start();
#endif
            otPlatLogOutput(&postResetNode.GetInstance(), OT_LOG_LEVEL_NOTE, "post-reset-log");
            Log("post-reset-platform-log");
#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Stop(&captured);
            VerifyOrQuit(captured.empty());
#endif

            VerifyOrQuit(observer.mEntries.size() == 1);
            VerifyOrQuit(observer.mEntries[0].mNodeId == postResetNode.GetId());
            VerifyOrQuit(observer.mEntries[0].mLogLevel == OT_LOG_LEVEL_NOTE);
            VerifyOrQuit(observer.mEntries[0].mLogLine == "post-reset-log");
        }

        nexus.SetLogToStdout(true);
        nexus.Reset();
        VerifyOrQuit(nexus.IsLogToStdoutEnabled());

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
        {
            static constexpr uint8_t           kChannel  = 15;
            static constexpr Mac::PanId        kPanId    = 0x2468;
            static constexpr Mac::ShortAddress kSrcShort = 0x1001;
            static constexpr Mac::ShortAddress kDstShort = 0x2002;

            Node                 &sender = nexus.CreateNode();
            ExternalNodeConfig    extConfig;
            ExternalNodeCallbacks extCallbacks;
            uint32_t              extNodeId  = kInvalidNodeId;
            uint32_t              extRxCount = 0;

            sender.SetPosition(0.0f, 0.0f, 0.0f);
            sender.Get<Mac::Mac>().SetEnabled(false);
            SuccessOrQuit(otPlatRadioEnable(&sender.GetInstance()));
            otPlatRadioSetPanId(&sender.GetInstance(), kPanId);
            otPlatRadioSetShortAddress(&sender.GetInstance(), kSrcShort);
            SuccessOrQuit(otPlatRadioReceive(&sender.GetInstance(), kChannel));

            observer.mPacketEventCount = 0;

            PrepareScheduledUnicastFrame(sender, kChannel, kPanId, kSrcShort, kDstShort, 0x11);
            SuccessOrQuit(otPlatRadioScheduleTx(&sender.GetInstance(), nexus.GetNowMicro64() + 100));

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Start();
#endif
            nexus.AdvanceTime(2);
#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Stop(&captured);
            VerifyOrQuit(captured.find("Failed to resolve dstNodeId") != std::string::npos);
#endif
            VerifyOrQuit(observer.mPacketEventCount == 1);

            extConfig.mX       = 5.0f;
            extConfig.mY       = 0.0f;
            extConfig.mZ       = 0.0f;
            extConfig.mChannel = kChannel;
            extConfig.mRxOn    = true;
            extConfig.mPowered = true;

            extCallbacks.mOnRadioRx = HandleExternalNodeRx;
            extCallbacks.mContext   = &extRxCount;

            SuccessOrQuit(nexus.RegisterExternalNode(extConfig, extCallbacks, extNodeId));
            VerifyOrQuit(nexus.HasExternalNode(extNodeId));

            PrepareScheduledUnicastFrame(sender, kChannel, kPanId, kSrcShort, kDstShort, 0x12);
            SuccessOrQuit(otPlatRadioScheduleTx(&sender.GetInstance(), nexus.GetNowMicro64() + 100));

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Start();
#endif
            nexus.AdvanceTime(2);
#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
            capture.Stop(&captured);
            VerifyOrQuit(captured.find("Failed to resolve dstNodeId") == std::string::npos);
#endif
            VerifyOrQuit(observer.mPacketEventCount == 2);
            VerifyOrQuit(extRxCount == 1);

            SuccessOrQuit(nexus.UnregisterExternalNode(extNodeId));
        }
#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

        nexus.RemoveObserver(observer);
    }
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::TestRemoveNode();
    ot::Nexus::TestSetNodePowered();
    ot::Nexus::TestCoreReset();
    ot::Nexus::TestLogObserverAndStdoutToggle();
    printf("All tests passed\n");
    return 0;
}
