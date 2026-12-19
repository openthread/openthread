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
#include "thread/thread_netif.hpp"
#include "thread/tmf.hpp"

namespace ot {
namespace Nexus {

static constexpr uint32_t kFormNetworkTime = 13 * 1000;
static constexpr uint32_t kAttachTime      = 20 * 1000;
static constexpr uint32_t kCslSyncTime     = 5 * 1000;

static constexpr uint32_t kCslPeriodMs = 4000;
static constexpr uint16_t kCslPeriod   = kCslPeriodMs * 1000 / OT_US_PER_TEN_SYMBOLS;

// Mirrors `kAckTimeoutGuard` and `kMaxSleepyChildAckTimeout` in `Tmf::Agent`.
static constexpr uint32_t kGuard         = 2 * 1000;
static constexpr uint32_t kMaxSleepyTime = Time::kOneDayInSec * 1000;

// Default CoAP parameters: ACK timeout 2 s, random factor 1.5, 4 retransmissions
// (checked against `Coap::TxParameters::GetDefault()` in `VerifyDefaultTxParameters()`).
static constexpr uint32_t kDefaultAckTimeout = 2000;
static constexpr uint8_t  kDefaultMaxRetx    = 4;
static constexpr uint32_t kRetxFactor        = (1U << (kDefaultMaxRetx + 1)) - 1;        // 31
static constexpr uint32_t kDefaultMaxSpan    = kRetxFactor * kDefaultAckTimeout * 3 / 2; // 93 s

static void VerifyDefaultTxParameters(void)
{
    const Coap::TxParameters &defaults = Coap::TxParameters::GetDefault();

    VerifyOrQuit(defaults.mAckTimeout == kDefaultAckTimeout);
    VerifyOrQuit(defaults.mAckRandomFactorNumerator == 3);
    VerifyOrQuit(defaults.mAckRandomFactorDenominator == 2);
    VerifyOrQuit(defaults.mMaxRetransmit == kDefaultMaxRetx);
}

// Child TMF behavior

struct ChildTmf
{
    // Installed as TMF interceptor on a child. Either drops all TMF
    // requests (no response, so the parent's request can only time
    // out or be aborted) or answers confirmable ones with an ACK.

    enum Mode : uint8_t
    {
        kDrop,
        kRespond,
    };

    void InstallInterceptor(Node &aNode, Mode aMode)
    {
        mNode    = &aNode;
        mMode    = aMode;
        mRxCount = 0;
        aNode.Get<Tmf::Agent>().SetInterceptor(&HandleRx, this);
    }

    static Error HandleRx(void *aContext, const Coap::Msg &aRxMsg)
    {
        return static_cast<ChildTmf *>(aContext)->HandleRx(aRxMsg);
    }

    Error HandleRx(const Coap::Msg &aRxMsg)
    {
        Error error = kErrorNone;

        VerifyOrExit(aRxMsg.IsRequest());

        mRxCount++;

        if ((mMode == kRespond) && aRxMsg.IsConfirmable())
        {
            SuccessOrQuit(mNode->Get<Tmf::Agent>().SendAckResponse(aRxMsg, Coap::kCodeChanged));
        }

        error = kErrorDrop;

    exit:
        return error;
    }

    Node    *mNode;
    Mode     mMode;
    uint32_t mRxCount;
};

// Parent request tracking

struct Request
{
    // Tracks a TMF request sent by the parent and the outcome passed
    // to its response handler.

    void Send(Core &aNexus, Node &aSender, const Ip6::Address &aDest, Coap::Type aType, const char *aName)
    {
        OwnedPtr<Coap::Message> message;

        mNexus    = &aNexus;
        mName     = aName;
        mDone     = false;
        mResult   = kErrorNone;
        mElapsed  = 0;
        mSendTime = aNexus.GetNow();

        message = (aType == Coap::kTypeConfirmable)
                      ? aSender.Get<Tmf::Agent>().AllocateAndInitConfirmablePostMessage(kUriDiagnosticGetRequest)
                      : aSender.Get<Tmf::Agent>().AllocateAndInitNonConfirmablePostMessage(kUriDiagnosticGetRequest);
        VerifyOrQuit(message != nullptr);

        SuccessOrQuit(aSender.Get<Tmf::Agent>().SendMessageTo(message.PassOwnership(), aDest, &HandleResponse, this));
    }

    static void HandleResponse(void *aContext, Coap::Msg *aMsg, Error aResult)
    {
        OT_UNUSED_VARIABLE(aMsg);

        static_cast<Request *>(aContext)->HandleResponse(aResult);
    }

    void HandleResponse(Error aResult)
    {
        VerifyOrQuit(!mDone);

        mDone    = true;
        mResult  = aResult;
        mElapsed = mNexus->GetNow() - mSendTime;

        Log("  %-14s -> %-16s after %lu ms", mName, ErrorToString(aResult), ToUlong(mElapsed));
    }

    void VerifyPending(void) const
    {
        if (mDone)
        {
            Log("  %s unexpectedly done", mName);
        }

        VerifyOrQuit(!mDone);
    }

    void VerifyDone(Error aResult, uint32_t aMinElapsed, uint32_t aMaxElapsed) const
    {
        if (!mDone || (mResult != aResult) || (mElapsed < aMinElapsed) || (mElapsed > aMaxElapsed))
        {
            Log("  %s: expected %s in [%lu, %lu] ms", mName, ErrorToString(aResult), ToUlong(aMinElapsed),
                ToUlong(aMaxElapsed));
        }

        VerifyOrQuit(mDone);
        VerifyOrQuit(mResult == aResult);
        VerifyOrQuit(mElapsed >= aMinElapsed);
        VerifyOrQuit(mElapsed <= aMaxElapsed);
    }

    // Expected lifetime of an unanswered CON request using `aAckTimeout`:
    // initial timeout `R` in [ackTimeout, 1.5 * ackTimeout], doubled on
    // each of the 4 retransmissions, giving `31 * R`.
    void VerifyConTimeout(uint32_t aAckTimeout) const
    {
        VerifyDone(kErrorResponseTimeout, kRetxFactor * aAckTimeout, kRetxFactor * (aAckTimeout * 3 / 2));
    }

    // An unanswered NON request with a response handler is kept for
    // exactly `aTimeout` (no retransmissions, no randomization).
    void VerifyNonTimeout(uint32_t aTimeout) const { VerifyDone(kErrorResponseTimeout, aTimeout, aTimeout); }

    Core       *mNexus;
    const char *mName;
    bool        mDone;
    Error       mResult;
    TimeMilli   mSendTime;
    uint32_t    mElapsed;
};

// Helpers

static uint32_t SedAckTimeout(uint32_t aChildTimeout)
{
    // Mirrors the non-CSL branch of `DetermineSleepyChildTxParameters()`.
    uint32_t timeout = Min<uint32_t>(aChildTimeout * 1000, kMaxSleepyTime - kGuard) + kGuard;

    return Max(timeout / kRetxFactor, kDefaultAckTimeout);
}

static uint32_t SedNonTimeout(uint32_t aChildTimeout)
{
    return Max(Min<uint32_t>(aChildTimeout * 1000, kMaxSleepyTime - kGuard) + kGuard, kDefaultMaxSpan);
}

static Child &FindChild(Node &aParent, Node &aChild)
{
    Child *child = aParent.Get<ChildTable>().FindChild(aChild.Get<Mac::Mac>().GetExtAddress(), Child::kInStateValid);

    VerifyOrQuit(child != nullptr);

    return *child;
}

static bool HasChild(Node &aParent, Node &aChild)
{
    return aParent.Get<ChildTable>().FindChild(aChild.Get<Mac::Mac>().GetExtAddress(),
                                               Child::kInStateAnyExceptInvalid) != nullptr;
}

static void AttachChild(Core &aNexus, Node &aParent, Node &aChild, Node::JoinMode aMode, uint32_t aTimeout)
{
    AllowLinkBetween(aParent, aChild);
    aChild.Get<Mle::Mle>().SetTimeout(aTimeout);
    aChild.Join(aParent, aMode);
    aNexus.AdvanceTime(kAttachTime);
    VerifyOrQuit(aChild.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(FindChild(aParent, aChild).GetTimeout() == aTimeout);
}

static void EnableCsl(Core &aNexus, Node &aParent, Node &aChild)
{
    aChild.Get<Mle::Mle>().SetCslPeriod(kCslPeriod);
    aNexus.AdvanceTime(kCslSyncTime);
    VerifyOrQuit(aChild.Get<Mac::Mac>().IsCslEnabled());
    VerifyOrQuit(FindChild(aParent, aChild).IsCslSynchronized());
}

static void AdvanceUntilDone(Core &aNexus, const Request *const *aRequests, uint8_t aNumRequests, uint32_t aMaxTime)
{
    static constexpr uint32_t kStep = 100;

    for (uint32_t time = 0;; time += kStep)
    {
        bool allDone = true;

        for (uint8_t i = 0; i < aNumRequests; i++)
        {
            allDone &= aRequests[i]->mDone;
        }

        VerifyOrExit(!allDone);
        VerifyOrQuit(time < aMaxTime);
        aNexus.AdvanceTime(kStep);
    }

exit:
    return;
}

static const Ip6::Address &LinkLocal(Node &aNode) { return aNode.Get<ThreadNetif>().GetLinkLocalAddress(); }
static const Ip6::Address &MlEid(Node &aNode) { return aNode.Get<Mle::Mle>().GetMeshLocalEid(); }
static const Ip6::Address &Rloc(Node &aNode) { return aNode.Get<Mle::Mle>().GetMeshLocalRloc(); }

void TestTmfSleepyChildTimeouts(void)
{
    /**
     * Verifies the CoAP ACK timeout used by a parent for TMF requests to its children:
     *
     * - SED (poll period 120 s, child timeout 240 s): a request is still delivered and answered after more than the
     *   default CoAP span (93 s). Unanswered, CON/NON requests last according to the child timeout.
     * - SED (child timeout 30 s): spreading the child timeout gives an ACK timeout below the default, so the default
     *   CON timing is kept.
     * - SSED (CSL period 4 s, child timeout 1000 s): the ACK timeout is derived from the CSL period, the child
     *   timeout is ignored. The NON timeout is not lower than the default max transmit wait.
     * - MED (rx-on-when-idle): default CoAP timing.
     * - Child timeout above one day (as known by the parent): clamped to one day.
     */

    static constexpr uint32_t kSed1Timeout    = 240;
    static constexpr uint32_t kSed1PollPeriod = 120 * 1000;
    static constexpr uint32_t kSed2Timeout    = 30;
    static constexpr uint32_t kSsedTimeout    = 1000;
    static constexpr uint32_t kMedTimeout     = 240;
    static constexpr uint32_t kHugeTimeout    = 2 * Time::kOneDayInSec;

    static constexpr uint32_t kCslAckTimeout = kCslPeriodMs + kGuard;

    Core     nexus;
    Node    &leader = nexus.CreateNode();
    Node    &sed1   = nexus.CreateNode();
    Node    &sed2   = nexus.CreateNode();
    Node    &ssed   = nexus.CreateNode();
    Node    &med    = nexus.CreateNode();
    ChildTmf sed1Tmf;
    ChildTmf sed2Tmf;
    ChildTmf ssedTmf;
    ChildTmf medTmf;
    Request  sync;
    Request  sed1Con;
    Request  sed1Non;
    Request  sed2Con;
    Request  ssedCon;
    Request  ssedNon;
    Request  medCon;

    leader.SetName("LEADER");
    sed1.SetName("SED_1");
    sed2.SetName("SED_2");
    ssed.SetName("SSED");
    med.SetName("MED");

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: Form network and attach children");

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    AttachChild(nexus, leader, sed1, Node::kAsSed, kSed1Timeout);
    SuccessOrQuit(sed1.Get<DataPollSender>().SetExternalPollPeriod(kSed1PollPeriod));
    AttachChild(nexus, leader, sed2, Node::kAsSed, kSed2Timeout);
    AttachChild(nexus, leader, ssed, Node::kAsSed, kSsedTimeout);
    EnableCsl(nexus, leader, ssed);
    AttachChild(nexus, leader, med, Node::kAsMed, kMedTimeout);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Requests to answering children succeed, also beyond the default CoAP span");

    sed1Tmf.InstallInterceptor(sed1, ChildTmf::kRespond);
    sed2Tmf.InstallInterceptor(sed2, ChildTmf::kRespond);
    ssedTmf.InstallInterceptor(ssed, ChildTmf::kRespond);
    medTmf.InstallInterceptor(med, ChildTmf::kRespond);

    // Synchronize with the polls of SED_1: the request is received
    // right after a data poll, the next one is a full poll period later.

    sync.Send(nexus, leader, MlEid(sed1), Coap::kTypeConfirmable, "sync");

    for (uint32_t time = 0; sed1Tmf.mRxCount == 0; time += 10)
    {
        VerifyOrQuit(time <= kSed1PollPeriod + 1000);
        nexus.AdvanceTime(10);
    }

    nexus.AdvanceTime(1000);
    sync.VerifyDone(kErrorNone, 0, kSed1PollPeriod + 1000);

    sed1Con.Send(nexus, leader, MlEid(sed1), Coap::kTypeConfirmable, "sed1 con");
    sed2Con.Send(nexus, leader, MlEid(sed2), Coap::kTypeConfirmable, "sed2 con");
    ssedCon.Send(nexus, leader, MlEid(ssed), Coap::kTypeConfirmable, "ssed con");
    medCon.Send(nexus, leader, MlEid(med), Coap::kTypeConfirmable, "med con");

    {
        const Request *requests[] = {&sed1Con, &sed2Con, &ssedCon, &medCon};

        AdvanceUntilDone(nexus, requests, GetArrayLength(requests), kSed1PollPeriod + 5000);
    }

    // With the default CoAP timing (at most 93 s) the request to SED_1 would have timed out.
    sed1Con.VerifyDone(kErrorNone, kDefaultMaxSpan + 1, kSed1PollPeriod + 1000);
    sed2Con.VerifyDone(kErrorNone, 0, kDefaultMaxSpan);
    ssedCon.VerifyDone(kErrorNone, 0, 2 * kCslPeriodMs);
    medCon.VerifyDone(kErrorNone, 0, 1000);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: Unanswered requests time out according to child type, CSL period and child timeout");

    sed1Tmf.InstallInterceptor(sed1, ChildTmf::kDrop);
    sed2Tmf.InstallInterceptor(sed2, ChildTmf::kDrop);
    ssedTmf.InstallInterceptor(ssed, ChildTmf::kDrop);
    medTmf.InstallInterceptor(med, ChildTmf::kDrop);

    VerifyOrQuit(FindChild(leader, ssed).IsCslSynchronized());

    sed1Con.Send(nexus, leader, MlEid(sed1), Coap::kTypeConfirmable, "sed1 con");
    sed1Non.Send(nexus, leader, MlEid(sed1), Coap::kTypeNonConfirmable, "sed1 non");
    sed2Con.Send(nexus, leader, MlEid(sed2), Coap::kTypeConfirmable, "sed2 con");
    ssedCon.Send(nexus, leader, MlEid(ssed), Coap::kTypeConfirmable, "ssed con");
    ssedNon.Send(nexus, leader, MlEid(ssed), Coap::kTypeNonConfirmable, "ssed non");
    medCon.Send(nexus, leader, MlEid(med), Coap::kTypeConfirmable, "med con");

    {
        const Request *requests[] = {&sed1Con, &sed1Non, &sed2Con, &ssedCon, &ssedNon, &medCon};

        AdvanceUntilDone(nexus, requests, GetArrayLength(requests), kRetxFactor * SedAckTimeout(kSed1Timeout) * 2);
    }

    // Sanity check the expected values: SED_2 falls back to the default
    // ACK timeout, SED_1 and SSED do not.
    VerifyOrQuit(SedAckTimeout(kSed2Timeout) == kDefaultAckTimeout);
    VerifyOrQuit(SedAckTimeout(kSed1Timeout) > kDefaultAckTimeout);
    VerifyOrQuit(kCslAckTimeout > kDefaultAckTimeout);
    VerifyOrQuit(SedNonTimeout(kSed1Timeout) == (kSed1Timeout * 1000 + kGuard));

    sed1Con.VerifyConTimeout(SedAckTimeout(kSed1Timeout));
    sed1Non.VerifyNonTimeout(SedNonTimeout(kSed1Timeout));
    sed2Con.VerifyConTimeout(kDefaultAckTimeout);
    ssedCon.VerifyConTimeout(kCslAckTimeout);
    ssedNon.VerifyNonTimeout(kDefaultMaxSpan);
    medCon.VerifyConTimeout(kDefaultAckTimeout);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 4: A child timeout above one day is clamped to one day");

    // Child timeouts above 8 hours cannot be set on an OpenThread child,
    // so set the timeout directly in the parent's child entry.
    FindChild(leader, sed1).SetTimeout(kHugeTimeout);
    VerifyOrQuit(SedNonTimeout(kHugeTimeout) == kMaxSleepyTime);

    sed1Con.Send(nexus, leader, MlEid(sed1), Coap::kTypeConfirmable, "sed1 con");
    sed1Non.Send(nexus, leader, MlEid(sed1), Coap::kTypeNonConfirmable, "sed1 non");

    {
        const Request *requests[] = {&sed1Con, &sed1Non};

        AdvanceUntilDone(nexus, requests, GetArrayLength(requests), kRetxFactor * SedAckTimeout(kHugeTimeout) * 2);
    }

    sed1Con.VerifyConTimeout(SedAckTimeout(kHugeTimeout));
    sed1Non.VerifyNonTimeout(kMaxSleepyTime);
    VerifyOrQuit(HasChild(leader, sed1));
}

//---------------------------------------------------------------------------------------------------------------------

void TestTmfSleepyChildRemoval(void)
{
    /**
     * Verifies that pending TMF requests to a sleepy child are aborted when the parent removes the child:
     *
     * - SED_1 detaches gracefully: its requests (to RLOC, ML-EID and link-local address, CON and NON) are aborted
     *   immediately. The request to SED_2 is kept.
     * - MED detaches gracefully: its request (default CoAP timing) is kept and times out normally.
     * - SSED disappears: its request is aborted when the parent removes it on child timeout, long before the CSL based
     *   CoAP timeout.
     * - The request to SED_2 times out normally.
     */

    static constexpr uint32_t kSedTimeout  = 240;
    static constexpr uint32_t kSsedTimeout = 30;
    static constexpr uint32_t kMedTimeout  = 240;

    static constexpr uint32_t kCslAckTimeout = kCslPeriodMs + kGuard;

    Core     nexus;
    Node    &leader = nexus.CreateNode();
    Node    &sed1   = nexus.CreateNode();
    Node    &sed2   = nexus.CreateNode();
    Node    &ssed   = nexus.CreateNode();
    Node    &med    = nexus.CreateNode();
    ChildTmf sed1Tmf;
    ChildTmf sed2Tmf;
    ChildTmf ssedTmf;
    ChildTmf medTmf;
    Request  sed1Rloc;
    Request  sed1MlEid;
    Request  sed1LinkLocal;
    Request  sed1Non;
    Request  sed2Con;
    Request  ssedCon;
    Request  medCon;

    leader.SetName("LEADER");
    sed1.SetName("SED_1");
    sed2.SetName("SED_2");
    ssed.SetName("SSED");
    med.SetName("MED");

    nexus.AdvanceTime(0);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    Log("---------------------------------------------------------------------------------------");
    Log("Step 1: Form network and attach children, children do not answer TMF requests");

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    AttachChild(nexus, leader, sed1, Node::kAsSed, kSedTimeout);
    AttachChild(nexus, leader, sed2, Node::kAsSed, kSedTimeout);
    AttachChild(nexus, leader, ssed, Node::kAsSed, kSsedTimeout);
    EnableCsl(nexus, leader, ssed);
    AttachChild(nexus, leader, med, Node::kAsMed, kMedTimeout);

    sed1Tmf.InstallInterceptor(sed1, ChildTmf::kDrop);
    sed2Tmf.InstallInterceptor(sed2, ChildTmf::kDrop);
    ssedTmf.InstallInterceptor(ssed, ChildTmf::kDrop);
    medTmf.InstallInterceptor(med, ChildTmf::kDrop);

    Log("---------------------------------------------------------------------------------------");
    Log("Step 2: Send requests to all children");

    sed1Rloc.Send(nexus, leader, Rloc(sed1), Coap::kTypeConfirmable, "sed1 rloc");
    sed1MlEid.Send(nexus, leader, MlEid(sed1), Coap::kTypeConfirmable, "sed1 ml-eid");
    sed1LinkLocal.Send(nexus, leader, LinkLocal(sed1), Coap::kTypeConfirmable, "sed1 ll");
    sed1Non.Send(nexus, leader, MlEid(sed1), Coap::kTypeNonConfirmable, "sed1 non");
    sed2Con.Send(nexus, leader, MlEid(sed2), Coap::kTypeConfirmable, "sed2 con");
    ssedCon.Send(nexus, leader, MlEid(ssed), Coap::kTypeConfirmable, "ssed con");
    medCon.Send(nexus, leader, MlEid(med), Coap::kTypeConfirmable, "med con");

    nexus.AdvanceTime(5 * 1000);

    sed1Rloc.VerifyPending();
    sed1MlEid.VerifyPending();
    sed1LinkLocal.VerifyPending();
    sed1Non.VerifyPending();
    sed2Con.VerifyPending();
    ssedCon.VerifyPending();
    medCon.VerifyPending();

    Log("---------------------------------------------------------------------------------------");
    Log("Step 3: SED_1 detaches, its requests are aborted");

    SuccessOrQuit(sed1.Get<Mle::Mle>().DetachGracefully(nullptr, nullptr));
    nexus.AdvanceTime(2 * 1000);
    VerifyOrQuit(!HasChild(leader, sed1));

    sed1Rloc.VerifyDone(kErrorAbort, 0, 10 * 1000);
    sed1MlEid.VerifyDone(kErrorAbort, 0, 10 * 1000);
    sed1LinkLocal.VerifyDone(kErrorAbort, 0, 10 * 1000);
    sed1Non.VerifyDone(kErrorAbort, 0, 10 * 1000);

    sed2Con.VerifyPending();
    ssedCon.VerifyPending();
    medCon.VerifyPending();

    Log("---------------------------------------------------------------------------------------");
    Log("Step 4: MED detaches, its request is not aborted");

    SuccessOrQuit(med.Get<Mle::Mle>().DetachGracefully(nullptr, nullptr));
    nexus.AdvanceTime(2 * 1000);
    VerifyOrQuit(!HasChild(leader, med));

    sed2Con.VerifyPending();
    ssedCon.VerifyPending();
    medCon.VerifyPending();

    Log("---------------------------------------------------------------------------------------");
    Log("Step 5: SSED disappears, its request is aborted on child timeout");

    UnallowLinkBetween(leader, ssed);

    {
        const Request *requests[] = {&ssedCon};

        AdvanceUntilDone(nexus, requests, GetArrayLength(requests), 2 * kSsedTimeout * 1000);
    }

    VerifyOrQuit(!HasChild(leader, ssed));
    ssedCon.VerifyDone(kErrorAbort, kSsedTimeout * 1000, kRetxFactor * kCslAckTimeout - 1);

    sed2Con.VerifyPending();

    Log("---------------------------------------------------------------------------------------");
    Log("Step 6: Remaining requests time out normally");

    {
        const Request *requests[] = {&sed2Con, &medCon};

        AdvanceUntilDone(nexus, requests, GetArrayLength(requests), kRetxFactor * SedAckTimeout(kSedTimeout) * 2);
    }

    sed2Con.VerifyConTimeout(SedAckTimeout(kSedTimeout));
    medCon.VerifyConTimeout(kDefaultAckTimeout);
    VerifyOrQuit(HasChild(leader, sed2));
}

} // namespace Nexus
} // namespace ot

int main(void)
{
    ot::Nexus::VerifyDefaultTxParameters();
    ot::Nexus::TestTmfSleepyChildTimeouts();
    ot::Nexus::TestTmfSleepyChildRemoval();
    printf("All tests passed\n");
    return 0;
}
