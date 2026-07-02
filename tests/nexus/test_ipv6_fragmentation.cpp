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
#include <string.h>

#include <openthread/error.h>
#include <openthread/ip6.h>
#include <openthread/message.h>
#include <openthread/thread.h>
#include <openthread/udp.h>
#include <openthread/platform/radio.h>

#include "mac/data_poll_sender.hpp"
#include "net/checksum.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"
#include "utils/history_tracker.hpp"

#include "net/ip6.hpp"

namespace ot {
namespace Nexus {

/** Time to advance for a node to form a network and become leader, in milliseconds. */
static constexpr uint32_t kFormNetworkTime = 13 * 1000;

/** Time to advance for a node to join as a child and upgrade to a router, in milliseconds. */
static constexpr uint32_t kAttachToRouterTime = 200 * 1000;

#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
/** Time to wait for ICMPv6 Echo response, in milliseconds. */
static constexpr uint32_t kEchoTimeout = 10 * 1000;

/** Time to wait for IPv6 fragmentation TX to complete or fail, in milliseconds. */
static constexpr uint32_t kFragTxTimeout = 10 * 1000;

/** Time to wait for fragmented indirect TX to a sleepy child, in milliseconds. */
static constexpr uint32_t kSedFragTxTimeout = 30 * 1000;

/** ICMP payload size that requires at least three IPv6 fragments. */
static constexpr uint16_t kMultiFragmentPayloadSize = 2600;

static bool     gForwardedPacketReceived = false;
static uint16_t gForwardedPacketLen      = 0;

struct IcmpResponseContext
{
    explicit IcmpResponseContext(uint16_t aIdentifier)
        : mIdentifier(aIdentifier)
        , mResponseReceived(false)
    {
    }

    uint16_t mIdentifier;
    bool     mResponseReceived;
};

struct Ip6FragTxDoneContext
{
    Ip6FragTxDoneContext(void)
        : mParentMessage(nullptr)
        , mInvoked(false)
        , mError(OT_ERROR_FAILED)
        , mInvokeCount(0)
    {
    }

    otMessage *mParentMessage;
    bool       mInvoked;
    otError    mError;
    uint32_t   mInvokeCount;
};

static void HandleIcmpResponse(void *aContext, otMessage *, const otMessageInfo *, const otIcmp6Header *aIcmpHeader)
{
    IcmpResponseContext    *context = static_cast<IcmpResponseContext *>(aContext);
    const Ip6::Icmp6Header *header  = AsCoreTypePtr(aIcmpHeader);

    if ((header->GetType() == Ip6::Icmp6Header::kTypeEchoReply) && (header->GetId() == context->mIdentifier))
    {
        context->mResponseReceived = true;
    }
}

static void HandleIp6FragTxDone(const otMessage *aMessage, otError aError, void *aContext)
{
    Ip6FragTxDoneContext *context = static_cast<Ip6FragTxDoneContext *>(aContext);

    VerifyOrQuit(context != nullptr);

    if (context->mParentMessage != nullptr)
    {
        VerifyOrQuit(aMessage == context->mParentMessage, "TX done callback invoked on a fragment message");
        VerifyOrQuit(AsCoreType(aMessage).GetSubType() != Message::kSubTypeIp6Fragment,
                     "TX done callback invoked on a fragment message");
    }

    context->mInvoked = true;
    context->mError   = aError;
    context->mInvokeCount++;
}

static void SendEchoRequestWithOptionalTxDoneCallback(Node               &aSender,
                                                      const Ip6::Address &aDestination,
                                                      uint16_t            aIdentifier,
                                                      uint16_t            aPayloadSize,
                                                      uint8_t             aHopLimit,
                                                      otMessageTxCallback aCallback,
                                                      void               *aCallbackContext)
{
    OwnedPtr<Message> messagePtr;
    Message          *message;
    Ip6::MessageInfo  messageInfo;

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().NewMessage(messagePtr));
    message = messagePtr.Release();
    SuccessOrQuit(message->SetLength(aPayloadSize));

    if (aCallback != nullptr)
    {
        otMessageRegisterTxCallback(message, aCallback, aCallbackContext);

        if (aCallbackContext != nullptr)
        {
            static_cast<Ip6FragTxDoneContext *>(aCallbackContext)->mParentMessage = message;
        }
    }

    messageInfo.SetPeerAddr(aDestination);
    messageInfo.SetHopLimit(aHopLimit);
    messageInfo.mAllowZeroHopLimit = true;

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().SendEchoRequest(*message, messageInfo, aIdentifier));
}

static void SendAndVerifyEchoWithTxDoneCallback(Core                 &aNexus,
                                                Node                 &aSender,
                                                const Ip6::Address   &aDestination,
                                                uint16_t              aIdentifier,
                                                uint16_t              aPayloadSize,
                                                uint8_t               aHopLimit,
                                                Ip6FragTxDoneContext &aTxDoneContext,
                                                bool                  aRegisterTxDoneCallback,
                                                bool                  aExpectTxDoneInvoked,
                                                bool                  aExpectTxDoneSuccess,
                                                bool                  aExpectEchoReply,
                                                uint32_t              aWaitTime)
{
    IcmpResponseContext icmpContext(aIdentifier);
    Ip6::Icmp::Handler  icmpHandler(HandleIcmpResponse, &icmpContext);

    aTxDoneContext.mInvoked     = false;
    aTxDoneContext.mError       = OT_ERROR_FAILED;
    aTxDoneContext.mInvokeCount = 0;

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

    SendEchoRequestWithOptionalTxDoneCallback(aSender, aDestination, aIdentifier, aPayloadSize, aHopLimit,
                                              aRegisterTxDoneCallback ? HandleIp6FragTxDone : nullptr, &aTxDoneContext);

    aNexus.AdvanceTime(aWaitTime);

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));

    if (aExpectTxDoneInvoked)
    {
        VerifyOrQuit(aTxDoneContext.mInvoked, "Message TX callback was not invoked");
        VerifyOrQuit(aTxDoneContext.mInvokeCount == 1, "Message TX callback invoked more than once");

        if (aExpectTxDoneSuccess)
        {
            VerifyOrQuit(aTxDoneContext.mError == OT_ERROR_NONE, "Expected successful message TX callback");
        }
        else
        {
            VerifyOrQuit(aTxDoneContext.mError != OT_ERROR_NONE, "Expected failed message TX callback");
        }
    }
    else
    {
        VerifyOrQuit(!aTxDoneContext.mInvoked, "Message TX callback invoked unexpectedly");
        VerifyOrQuit(aTxDoneContext.mInvokeCount == 0, "Message TX callback invoked unexpectedly");
    }

    if (aExpectEchoReply)
    {
        VerifyOrQuit(icmpContext.mResponseReceived, "Expected Echo Reply was not received");
    }
    else
    {
        VerifyOrQuit(!icmpContext.mResponseReceived, "Received unexpected Echo Reply");
    }
}

static uint32_t CountIp6FragmentMeshTx(const Node &aNode, const Ip6::Address &aDestination, bool aTxSuccess)
{
    HistoryTracker::Iterator           iter;
    uint32_t                           age;
    uint32_t                           count = 0;
    const HistoryTracker::MessageInfo *info;

    iter.Init();

    while ((info = aNode.Get<HistoryTracker::Local>().IterateTxHistory(iter, age)) != nullptr)
    {
        if ((info->mIpProto == Ip6::kProtoFragment) && (AsCoreType(&info->mDestination.mAddress) == aDestination) &&
            (info->mTxSuccess == aTxSuccess))
        {
            count++;
        }
    }

    return count;
}

static void SendAndVerifyThreeFragAbortOnSecondNoAck(Core                 &aNexus,
                                                     Node                 &aSender,
                                                     Node                 &aReceiver,
                                                     const Ip6::Address   &aDestination,
                                                     uint16_t              aIdentifier,
                                                     uint16_t              aPayloadSize,
                                                     uint8_t               aHopLimit,
                                                     Ip6FragTxDoneContext &aTxDoneContext,
                                                     uint32_t              aWaitTime)
{
    IcmpResponseContext icmpContext(aIdentifier);
    Ip6::Icmp::Handler  icmpHandler(HandleIcmpResponse, &icmpContext);
    const uint32_t      baselineSuccessFragTx = CountIp6FragmentMeshTx(aSender, aDestination, /* aTxSuccess */ true);
    const uint32_t      baselineFailedFragTx  = CountIp6FragmentMeshTx(aSender, aDestination, /* aTxSuccess */ false);
    const uint32_t      baselineFragTx        = baselineSuccessFragTx + baselineFailedFragTx;
    bool                routerAsleep          = false;
    uint32_t            elapsed               = 0;

    aTxDoneContext.mParentMessage = nullptr;
    aTxDoneContext.mInvoked       = false;
    aTxDoneContext.mError         = OT_ERROR_FAILED;
    aTxDoneContext.mInvokeCount   = 0;

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

    SendEchoRequestWithOptionalTxDoneCallback(aSender, aDestination, aIdentifier, aPayloadSize, aHopLimit,
                                              HandleIp6FragTxDone, &aTxDoneContext);

    while (!aTxDoneContext.mInvoked && (elapsed < aWaitTime))
    {
        const uint32_t fragTxCount = CountIp6FragmentMeshTx(aSender, aDestination, /* aTxSuccess */ true) +
                                     CountIp6FragmentMeshTx(aSender, aDestination, /* aTxSuccess */ false);

        if (!routerAsleep && ((fragTxCount - baselineFragTx) >= 1))
        {
            SuccessOrQuit(otPlatRadioSleep(&aReceiver.GetInstance()));
            routerAsleep = true;
        }

        aNexus.AdvanceTime(1);
        elapsed++;
    }

    if (routerAsleep)
    {
        SuccessOrQuit(otPlatRadioReceive(&aReceiver.GetInstance(), aReceiver.Get<Mac::Mac>().GetPanChannel()));
    }

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));

    VerifyOrQuit(aTxDoneContext.mInvoked, "Message TX callback was not invoked");
    VerifyOrQuit(aTxDoneContext.mInvokeCount == 1, "Message TX callback invoked more than once");
    VerifyOrQuit(aTxDoneContext.mError == OT_ERROR_NO_ACK, "Expected OT_ERROR_NO_ACK on second fragment failure");
    VerifyOrQuit(!icmpContext.mResponseReceived, "Received unexpected Echo Reply");

    {
        const uint32_t successFragTxDelta =
            CountIp6FragmentMeshTx(aSender, aDestination, /* aTxSuccess */ true) - baselineSuccessFragTx;
        const uint32_t failedFragTxDelta =
            CountIp6FragmentMeshTx(aSender, aDestination, /* aTxSuccess */ false) - baselineFailedFragTx;

        VerifyOrQuit(successFragTxDelta == 1, "Expected one successful IPv6 fragment mesh TX");
        VerifyOrQuit(failedFragTxDelta == 1, "Expected one failed IPv6 fragment mesh TX");
        VerifyOrQuit((successFragTxDelta + failedFragTxDelta) == 2,
                     "Expected exactly two IPv6 fragment mesh TX attempts");
        VerifyOrQuit((successFragTxDelta + failedFragTxDelta) < 3, "Third IPv6 fragment was transmitted");
    }
}

static void SendAndVerifyConcurrentFragTx(Core                 &aNexus,
                                          Node                 &aSender,
                                          Node                 &aReceiver,
                                          Ip6FragTxDoneContext &aTxDoneContext1,
                                          Ip6FragTxDoneContext &aTxDoneContext2,
                                          uint32_t              aWaitTime)
{
    static constexpr uint16_t kPingId1 = 0x7890;
    static constexpr uint16_t kPingId2 = 0x7891;

    IcmpResponseContext icmp1(kPingId1);
    IcmpResponseContext icmp2(kPingId2);
    Ip6::Icmp::Handler  icmpHandler1(HandleIcmpResponse, &icmp1);
    Ip6::Icmp::Handler  icmpHandler2(HandleIcmpResponse, &icmp2);

    aTxDoneContext1.mParentMessage = nullptr;
    aTxDoneContext1.mInvoked       = false;
    aTxDoneContext1.mError         = OT_ERROR_FAILED;
    aTxDoneContext1.mInvokeCount   = 0;

    aTxDoneContext2.mParentMessage = nullptr;
    aTxDoneContext2.mInvoked       = false;
    aTxDoneContext2.mError         = OT_ERROR_FAILED;
    aTxDoneContext2.mInvokeCount   = 0;

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().RegisterHandler(icmpHandler1));
    SuccessOrQuit(aSender.Get<Ip6::Icmp>().RegisterHandler(icmpHandler2));

    // Start both fragmented datagrams before either completes.
    SendEchoRequestWithOptionalTxDoneCallback(aSender, aReceiver.Get<Mle::Mle>().GetMeshLocalEid(), kPingId1,
                                              kMultiFragmentPayloadSize, 64, HandleIp6FragTxDone, &aTxDoneContext1);
    SendEchoRequestWithOptionalTxDoneCallback(aSender, aReceiver.Get<Mle::Mle>().GetMeshLocalEid(), kPingId2, 1952, 64,
                                              HandleIp6FragTxDone, &aTxDoneContext2);

    aNexus.AdvanceTime(aWaitTime);

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().UnregisterHandler(icmpHandler1));
    SuccessOrQuit(aSender.Get<Ip6::Icmp>().UnregisterHandler(icmpHandler2));

    VerifyOrQuit(aTxDoneContext1.mInvoked, "First concurrent message TX callback was not invoked");
    VerifyOrQuit(aTxDoneContext1.mInvokeCount == 1, "First concurrent message TX callback invoked more than once");
    VerifyOrQuit(aTxDoneContext1.mError == OT_ERROR_NONE, "First concurrent message TX callback failed");

    VerifyOrQuit(aTxDoneContext2.mInvoked, "Second concurrent message TX callback was not invoked");
    VerifyOrQuit(aTxDoneContext2.mInvokeCount == 1, "Second concurrent message TX callback invoked more than once");
    VerifyOrQuit(aTxDoneContext2.mError == OT_ERROR_NONE, "Second concurrent message TX callback failed");

    VerifyOrQuit(aTxDoneContext1.mParentMessage != nullptr);
    VerifyOrQuit(aTxDoneContext2.mParentMessage != nullptr);
    VerifyOrQuit(aTxDoneContext1.mParentMessage != aTxDoneContext2.mParentMessage,
                 "Concurrent fragmented sends reused the same parent message");

    VerifyOrQuit(icmp1.mResponseReceived, "Did not receive Echo Reply for first concurrent ping");
    VerifyOrQuit(icmp2.mResponseReceived, "Did not receive Echo Reply for second concurrent ping");
}

static void TestFragmentUnfragmentablePartExceedsMtu(Node &aRouter)
{
    // Regression test: `Fragments::SendIpFragment()` must fail cleanly with `kErrorNoBufs` when the
    // datagram's unfragmentable part (simulated here via `SetOffset()`) plus the IPv6 `FragmentHeader`
    // does not fit within the fragmentation MTU (1280 bytes), instead of underflowing the
    // MTU-remaining computation, which would otherwise wrap around into a huge bogus value and produce
    // a single oversized, malformed "final" IP fragment.
    static constexpr uint16_t kMessageLength    = 2000;
    static constexpr uint16_t kInvalidOffsets[] = {
        1271, // One byte remains after the Fragment Header, which rounds down to zero payload.
        1275, // The unfragmentable part plus the Fragment Header exceeds the MTU.
    };

    for (uint16_t offset : kInvalidOffsets)
    {
        Message *message = aRouter.Get<MessagePool>().Allocate(Message::kTypeIp6);

        VerifyOrQuit(message != nullptr);
        SuccessOrQuit(message->SetLength(kMessageLength));
        message->SetOffset(offset);

        VerifyOrQuit(aRouter.Get<Ip6::Fragments>().FragmentDatagram(*message, Ip6::kProtoUdp) == kErrorNoBufs,
                     "Expected kErrorNoBufs when no fragment payload fits within the MTU");

        message->Free();
    }
}

static void TestHandleIpFragmentTxDoneIgnoresRepeatedCompletion(Node &aRouter)
{
    // Regression test: `Fragments::HandleIpFragmentTxDone()` must clear the fragment's link to its parent
    // before completing the fragmentation chain. Otherwise, a second (erroneous) invocation for the same
    // fragment would read a dangling pointer to the already-freed parent message.
    static constexpr uint16_t kUnfragPartLen = 40; // Simulated IPv6 header length.
    static constexpr uint16_t kFragPayload   = 8;  // Arbitrary small fragment payload.

    Ip6FragTxDoneContext ctx;
    Message             *parent   = aRouter.Get<MessagePool>().Allocate(Message::kTypeIp6);
    Message             *fragment = aRouter.Get<MessagePool>().Allocate(Message::kTypeIp6);
    otIpCounters         countersBefore;
    otIpCounters         countersAfter;
    otIpCounters         countersAfterRepeat;

    VerifyOrQuit(parent != nullptr);
    VerifyOrQuit(fragment != nullptr);

    SuccessOrQuit(parent->SetLength(kUnfragPartLen + kFragPayload));
    parent->SetOffset(kUnfragPartLen);
    parent->SetIp6FragTxActive(true);
    // `SendIpFragment()` advances the next offset past the payload of the fragment it builds.
    parent->SetIp6FragNextOffset(kFragPayload);
    otMessageRegisterTxCallback(parent, HandleIp6FragTxDone, &ctx);
    ctx.mParentMessage = parent;

    SuccessOrQuit(fragment->SetLength(kUnfragPartLen + sizeof(Ip6::FragmentHeader) + kFragPayload));
    fragment->SetOffset(kUnfragPartLen);
    fragment->SetSubType(Message::kSubTypeIp6Fragment);
    fragment->SetFragmentParent(parent);
    fragment->SetTxSuccess(true);

    // Copy the counters by value because `otThreadGetIp6Counters()` returns live internal state. Completing
    // the synthetic parent/fragment pair synchronously avoids unrelated MLE traffic changing the counters.
    countersBefore = *otThreadGetIp6Counters(&aRouter.GetInstance());

    aRouter.Get<Ip6::Fragments>().HandleIpFragmentTxDone(*fragment, kErrorNone);

    countersAfter = *otThreadGetIp6Counters(&aRouter.GetInstance());

    VerifyOrQuit(ctx.mInvoked, "Parent TX callback was not invoked on fragmentation completion");
    VerifyOrQuit(ctx.mInvokeCount == 1, "Parent TX callback invoked an unexpected number of times");
    VerifyOrQuit(ctx.mError == OT_ERROR_NONE, "Expected successful fragmentation completion");
    VerifyOrQuit(countersAfter.mTxSuccess == countersBefore.mTxSuccess + 1,
                 "Fragmented IPv6 datagram TX was not counted exactly once");
    VerifyOrQuit(countersAfter.mTxFailure == countersBefore.mTxFailure,
                 "Unexpected IPv6 TX failure count after successful completion");

    // Simulate the exact bug scenario flagged in review: an accidental repeated invocation of the TX-done
    // handler for the same (now-completed) fragment. This must be a safe no-op; without the fix, this
    // would dereference the freed `parent` message.
    aRouter.Get<Ip6::Fragments>().HandleIpFragmentTxDone(*fragment, kErrorNone);

    countersAfterRepeat = *otThreadGetIp6Counters(&aRouter.GetInstance());

    VerifyOrQuit(ctx.mInvokeCount == 1,
                 "Repeated TX-done invocation for the same fragment incorrectly re-triggered completion");
    VerifyOrQuit(countersAfterRepeat.mTxSuccess == countersAfter.mTxSuccess,
                 "Repeated TX-done invocation incremented the IPv6 TX success counter");
    VerifyOrQuit(countersAfterRepeat.mTxFailure == countersAfter.mTxFailure,
                 "Repeated TX-done invocation incremented the IPv6 TX failure counter");

    fragment->Free();
}

static void PoisonMessagePool(Node &aNode, uint8_t aPattern)
{
    // Exhausts and immediately refills the entire free message-buffer pool with a known,
    // non-zero byte pattern. The default static message pool is `calloc()`-initialized only
    // once at start-up, so a message buffer that has never been used before reads back as
    // all-zero. To reliably observe a bug where some region of a freshly allocated message
    // buffer is left unwritten, that region must first be poisoned with a recognizable,
    // non-zero pattern; otherwise the all-zero content could accidentally look "valid" (e.g.,
    // decode as a benign, skippable IPv6 option) and mask the bug.
    //
    // Freeing returns buffers to the head of the (LIFO) free list, so poisoning the entire
    // pool right before the operation under test guarantees that whichever buffers get
    // reused next still contain `aPattern`.
    //
    // Each primer is allocated via `Ip6::NewMessage()`, the very same allocator (with the same
    // `ReservedHeaderSize::kIp6Message` reserved header size) that `Fragments::SendIpFragment()`
    // uses for each IPv6 fragment it builds. This guarantees that a primer's poisoned logical
    // bytes [0, `ReservedHeaderSize::kIp6Message`) -- which is exactly the unfragmentable-part
    // region under test -- physically line up with the same region of any fragment message that
    // later reuses the same underlying buffer.
    //
    // `MessagePool::GetFreeBufferCount()` is not tracked on every build configuration (e.g. an
    // externally-heap-backed message pool reports it as unknown), so a generously large fixed
    // count is used instead of the exact free count.
    static constexpr uint16_t kNumPrimers = 64;

    Message **messages = new Message *[kNumPrimers];
    uint8_t  *fill     = new uint8_t[ReservedHeaderSize::kIp6Message];
    uint16_t  count;

    memset(fill, aPattern, ReservedHeaderSize::kIp6Message);

    for (count = 0; count < kNumPrimers; count++)
    {
        OwnedPtr<Message> message;

        if (aNode.Get<Ip6::Ip6>().NewMessage(message) != kErrorNone)
        {
            break;
        }

        SuccessOrQuit(message->AppendBytes(fill, ReservedHeaderSize::kIp6Message));
        messages[count] = message.Release();
    }

    VerifyOrQuit(count > 0, "Could not allocate any message buffer to poison");

    for (uint16_t i = 0; i < count; i++)
    {
        messages[i]->Free();
    }

    delete[] fill;
    delete[] messages;
}

static void TestFragmentedMulticastCarriesValidHopByHopOption(Core &aNexus, Node &aSender)
{
    // A large Echo Request sent to a realm-local multicast address is fragmented by
    // `Fragments::SendIpFragment()`, which inserts a Hop-by-Hop MPL Option into *every* produced
    // IP fragment. A receiving/forwarding neighbor parses each fragment's Hop-by-Hop Option
    // *before* it ever reaches the Fragment Header (see `Ip6::HandleExtensionHeaders()`), i.e.,
    // well before IP reassembly. A malformed Hop-by-Hop Option causes that individual fragment
    // to be dropped outright.
    //
    // The sender's message-buffer pool is poisoned beforehand so that a never-written Hop-by-Hop
    // Option region of a fragment's buffer does not simply happen to read back as all-zero
    // (which a fresh, unused buffer would, and which parses as a benign skippable option). The
    // poison pattern's top two bits (`0xc0`) decode as a non-skippable, non-MPL IPv6 Option
    // action, so a fragment with a malformed Hop-by-Hop Option is guaranteed to fail Option
    // parsing and be dropped by its neighbor.
    static constexpr uint16_t kPingId      = 0xfeed;
    static constexpr uint16_t kPayloadSize = 1300; // Requires IPv6 fragmentation (> kMinimalMtu).

    IcmpResponseContext icmpContext(kPingId);
    Ip6::Icmp::Handler  icmpHandler(HandleIcmpResponse, &icmpContext);

    PoisonMessagePool(aSender, 0xff);

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelDebg));

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

    SendEchoRequestWithOptionalTxDoneCallback(aSender, Ip6::Address::GetRealmLocalAllNodesMulticast(), kPingId,
                                              kPayloadSize, 64, nullptr, nullptr);

    aNexus.AdvanceTime(kFragTxTimeout);

    SuccessOrQuit(aSender.Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));

    VerifyOrQuit(icmpContext.mResponseReceived,
                 "Expected Echo Reply was not received: an IPv6 fragment's Hop-by-Hop Option was likely malformed");
}

static void TestMeshForwarderStopAbortsInFlightFragmentation(Node &aSender, const Ip6::Address &aDestination)
{
    // Regression test: `MeshForwarder::Stop()` used to free queued messages directly (bypassing
    // `FinalizeMessageDirectTx()`), so an in-flight IPv6 fragmentation chain's parent datagram (which is
    // intentionally kept off the mesh send queue) was never freed nor had its TX callback invoked.
    static constexpr uint16_t kPingId = 0x9abd;

    Ip6FragTxDoneContext txDoneContext;

    SendEchoRequestWithOptionalTxDoneCallback(aSender, aDestination, kPingId, kMultiFragmentPayloadSize, 64,
                                              HandleIp6FragTxDone, &txDoneContext);

    // No simulated time is advanced, so the first fragment is still waiting in `Ip6::mSendQueue`.
    // Bringing the interface down must abort both this fragment and its off-queue parent.
    SuccessOrQuit(otIp6SetEnabled(&aSender.GetInstance(), false));

    VerifyOrQuit(txDoneContext.mInvoked,
                 "Parent TX callback was not invoked when MeshForwarder::Stop() aborted an in-flight "
                 "IPv6 fragmentation");
    VerifyOrQuit(txDoneContext.mInvokeCount == 1, "Parent TX callback invoked more than once");
    VerifyOrQuit(txDoneContext.mError != OT_ERROR_NONE, "Expected a failure error for an aborted fragmented TX");

    SuccessOrQuit(otIp6SetEnabled(&aSender.GetInstance(), true));
}

static void MyCustomIp6ReceiveCallback(otMessage *aMessage, void *aContext)
{
    OT_UNUSED_VARIABLE(aContext);
    Message    &message = *AsCoreTypePtr(aMessage);
    Ip6::Header header;
    if (header.ParseFrom(message) == kErrorNone)
    {
        if (header.GetNextHeader() == Ip6::kProtoUdp && message.GetLength() == 640)
        {
            gForwardedPacketReceived = true;
            gForwardedPacketLen      = message.GetLength();
            Log("MyCustomIp6ReceiveCallback: Received forwarded packet of length %u", gForwardedPacketLen);
        }
    }
}

static void SendGapFragment1(Node &aRouter, const Ip6::Address &aLeaderEid, uint32_t aIdentification)
{
    Message *message = aRouter.Get<MessagePool>().Allocate(Message::kTypeIp6);
    VerifyOrQuit(message != nullptr);

    // 1. Outer IPv6 Header
    Ip6::Header outerHeader;
    outerHeader.InitVersionTrafficClassFlow();
    outerHeader.SetPayloadLength(56); // 8 bytes (Fragment Header) + 40 bytes (Inner IPv6) + 8 bytes (UDP Header)
    outerHeader.SetNextHeader(Ip6::kProtoFragment);
    outerHeader.SetHopLimit(64);
    outerHeader.SetSource(aRouter.Get<Mle::Mle>().GetMeshLocalEid());
    outerHeader.SetDestination(aLeaderEid);
    SuccessOrQuit(message->Append(outerHeader));

    // 2. Fragment Header
    Ip6::FragmentHeader fragmentHeader;
    fragmentHeader.Init();
    fragmentHeader.SetNextHeader(Ip6::kProtoIp6);
    fragmentHeader.SetOffset(0);
    fragmentHeader.SetMoreFlag();
    fragmentHeader.SetIdentification(aIdentification);
    SuccessOrQuit(message->Append(fragmentHeader));

    // 3. Inner IPv6 Header and UDP Header (Payload of Fragment 1)
    Ip6::Header innerHeader;
    innerHeader.InitVersionTrafficClassFlow();
    innerHeader.SetPayloadLength(600); // 600 bytes inner payload to stay under MTU limit
    innerHeader.SetNextHeader(Ip6::kProtoUdp);
    innerHeader.SetHopLimit(64);
    innerHeader.SetSource(aLeaderEid);
    innerHeader.SetDestination(aRouter.Get<Mle::Mle>().GetMeshLocalEid());
    SuccessOrQuit(message->Append(innerHeader));

    Ip6::UdpHeader udpHeader;
    udpHeader.Clear();
    udpHeader.SetSourcePort(1234);
    udpHeader.SetDestinationPort(12345);
    udpHeader.SetLength(600);
    SuccessOrQuit(message->Append(udpHeader));

    // Set message priority/etc
    SuccessOrQuit(message->SetPriority(Message::kPriorityNormal));

    // Send it
    SuccessOrQuit(aRouter.Get<Ip6::Ip6>().SendRaw(OwnedPtr<Message>(message)));
}

static void SendGapFragment2(Node &aRouter, const Ip6::Address &aLeaderEid, uint32_t aIdentification)
{
    Message *message = aRouter.Get<MessagePool>().Allocate(Message::kTypeIp6);
    VerifyOrQuit(message != nullptr);

    // 1. Outer IPv6 Header
    Ip6::Header outerHeader;
    outerHeader.InitVersionTrafficClassFlow();
    outerHeader.SetPayloadLength(8); // 8 bytes (Fragment Header)
    outerHeader.SetNextHeader(Ip6::kProtoFragment);
    outerHeader.SetHopLimit(64);
    outerHeader.SetSource(aRouter.Get<Mle::Mle>().GetMeshLocalEid());
    outerHeader.SetDestination(aLeaderEid);
    SuccessOrQuit(message->Append(outerHeader));

    // 2. Fragment Header
    Ip6::FragmentHeader fragmentHeader;
    fragmentHeader.Init();
    fragmentHeader.SetNextHeader(Ip6::kProtoIp6);
    fragmentHeader.SetOffset(80);   // 80 * 8 = 640 bytes (under MTU limit)
    fragmentHeader.ClearMoreFlag(); // M = 0
    fragmentHeader.SetIdentification(aIdentification);
    SuccessOrQuit(message->Append(fragmentHeader));

    // Set message priority/etc
    SuccessOrQuit(message->SetPriority(Message::kPriorityNormal));

    // Send it
    SuccessOrQuit(aRouter.Get<Ip6::Ip6>().SendRaw(OwnedPtr<Message>(message)));
}

void TestIPv6Fragmentation(void)
{
    /**
     * Test IPv6 Fragmentation
     *
     * Topology:
     * - Leader
     * - Router
     * - Sleepy End Device
     *
     * Description:
     * Validates IPv6 fragmentation TX, reassembly, TX done callbacks, and negative cases.
     */

    Core nexus;

    Node &leader = nexus.CreateNode();
    Node &router = nexus.CreateNode();
    Node &sed    = nexus.CreateNode();

    Ip6FragTxDoneContext txDoneContext;
    Ip6FragTxDoneContext concurrentTxDoneContext1;
    Ip6FragTxDoneContext concurrentTxDoneContext2;
    Ip6FragTxDoneContext sedTxDoneContext;

    leader.SetName("LEADER");
    router.SetName("ROUTER");
    sed.SetName("SED");

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    Log("Step 1: Form network");

    AllowLinkBetween(leader, router);
    AllowLinkBetween(leader, sed);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    sed.Join(leader, Node::kAsSed);
    nexus.AdvanceTime(10 * 1000);
    VerifyOrQuit(sed.Get<Mle::Mle>().IsChild());
    SuccessOrQuit(sed.Get<DataPollSender>().SetExternalPollPeriod(1000));

    Log("Step 2: Large Echo Request from Leader to Router (1952 bytes payload)");
    // 1952 bytes payload + 8 bytes ICMP header + 40 bytes IPv6 header = 2000 bytes.
    // This exceeds the 1280 bytes MTU and triggers IPv6 fragmentation.
    nexus.SendAndVerifyEchoRequest(leader, router.Get<Mle::Mle>().GetMeshLocalEid(), 1952, 64, kEchoTimeout);

    Log("Step 3: Large Echo Request from Router to Leader (1831 bytes payload)");
    // 1831 bytes payload + 8 bytes ICMP header + 40 bytes IPv6 header = 1879 bytes.
    // This exceeds the 1280 bytes MTU and triggers IPv6 fragmentation.
    nexus.SendAndVerifyEchoRequest(router, leader.Get<Mle::Mle>().GetMeshLocalEid(), 1831, 64, kEchoTimeout);

    Log("Step 4: Message TX callback on fragmented datagram success");
    SendAndVerifyEchoWithTxDoneCallback(nexus, leader, router.Get<Mle::Mle>().GetMeshLocalEid(), 0x2345, 1952, 64,
                                        txDoneContext, /* aRegisterTxDoneCallback */ true,
                                        /* aExpectTxDoneInvoked */ true,
                                        /* aExpectTxDoneSuccess */ true,
                                        /* aExpectEchoReply */ true, kFragTxTimeout);

    Log("Step 5: Message TX callback on non-fragmented datagram");
    SendAndVerifyEchoWithTxDoneCallback(nexus, leader, router.Get<Mle::Mle>().GetMeshLocalEid(), 0x3456, 32, 64,
                                        txDoneContext, /* aRegisterTxDoneCallback */ true,
                                        /* aExpectTxDoneInvoked */ true,
                                        /* aExpectTxDoneSuccess */ true,
                                        /* aExpectEchoReply */ true, kEchoTimeout);

    Log("Step 6: Multi-fragment echo request (3+ IPv6 fragments)");
    SendAndVerifyEchoWithTxDoneCallback(nexus, leader, router.Get<Mle::Mle>().GetMeshLocalEid(), 0x4567,
                                        kMultiFragmentPayloadSize, 64, txDoneContext,
                                        /* aRegisterTxDoneCallback */ true,
                                        /* aExpectTxDoneInvoked */ true,
                                        /* aExpectTxDoneSuccess */ true,
                                        /* aExpectEchoReply */ true, kFragTxTimeout);

    Log("Step 7: Concurrent fragmented echo requests from same node");
    SendAndVerifyConcurrentFragTx(nexus, leader, router, concurrentTxDoneContext1, concurrentTxDoneContext2,
                                  kFragTxTimeout);

    Log("Step 8: Second IPv6 fragment NO_ACK aborts remaining fragments");
    SendAndVerifyThreeFragAbortOnSecondNoAck(nexus, leader, router, router.Get<Mle::Mle>().GetMeshLocalEid(), 0x6789,
                                             kMultiFragmentPayloadSize, 64, txDoneContext, kFragTxTimeout);

    Log("Step 9: TX failure aborts fragmented transmission on first fragment");
    SuccessOrQuit(otPlatRadioSleep(&router.GetInstance()));
    SendAndVerifyEchoWithTxDoneCallback(nexus, leader, router.Get<Mle::Mle>().GetMeshLocalEid(), 0x5678, 1952, 64,
                                        txDoneContext, /* aRegisterTxDoneCallback */ true,
                                        /* aExpectTxDoneInvoked */ true,
                                        /* aExpectTxDoneSuccess */ false,
                                        /* aExpectEchoReply */ false, kFragTxTimeout);
    SuccessOrQuit(otPlatRadioReceive(&router.GetInstance(), router.Get<Mac::Mac>().GetPanChannel()));

    Log("Step 10: Fragment reassembly gap check");
    gForwardedPacketReceived = false;
    gForwardedPacketLen      = 0;

    // Register the custom receive callback on Router to intercept the forwarded packet.
    router.Get<Ip6::Ip6>().SetReceiveCallback(MyCustomIp6ReceiveCallback, nullptr);

    {
        uint32_t identification = 0x12345677;

        Log("Sending non-initial Fragment (offset=640, M=0)");
        SendGapFragment2(router, leader.Get<Mle::Mle>().GetMeshLocalEid(), identification);
        nexus.AdvanceTime(100);
        VerifyOrQuit(leader.Get<Ip6::Fragments>().GetReassemblyQueue().GetHead() == nullptr,
                     "A non-initial fragment created a reassembly context");

        identification++;
        Log("Sending Fragment 1 (offset=0, M=1)");
        SendGapFragment1(router, leader.Get<Mle::Mle>().GetMeshLocalEid(), identification);
        nexus.AdvanceTime(100); // Short wait

        Log("Sending Fragment 2 (offset=640, M=0)");
        SendGapFragment2(router, leader.Get<Mle::Mle>().GetMeshLocalEid(), identification);
        nexus.AdvanceTime(1000); // Wait for reassembly and forwarding
    }

    // Check if the packet was received (Expect no packet received in patched version!)
    VerifyOrQuit(!gForwardedPacketReceived, "Reassembly gap check failed: forwarded packet was received!");
    Log("Success: No forwarded packet was received. Reassembly gap is properly handled!");

    // Restore default receive callback on Router
    router.Get<Ip6::Ip6>().SetReceiveCallback(Node::HandleIp6Receive, &router);

    Log("Step 11: Fragmentation fails cleanly when unfragmentable part exceeds the MTU");
    TestFragmentUnfragmentablePartExceedsMtu(router);

    Log("Step 12: IPv6 fragment TX completion updates counters exactly once");
    TestHandleIpFragmentTxDoneIgnoresRepeatedCompletion(router);

    Log("Step 13: Fragmented indirect TX to a sleepy child");
    SendAndVerifyEchoWithTxDoneCallback(nexus, leader, sed.Get<Mle::Mle>().GetMeshLocalEid(), 0x9abc, 1952, 64,
                                        sedTxDoneContext, /* aRegisterTxDoneCallback */ true,
                                        /* aExpectTxDoneInvoked */ true,
                                        /* aExpectTxDoneSuccess */ true,
                                        /* aExpectEchoReply */ true, kSedFragTxTimeout);

    Log("Step 14: Large Echo Request to own address is fragmented and reassembled locally");
    SendAndVerifyEchoWithTxDoneCallback(nexus, leader, leader.Get<Mle::Mle>().GetMeshLocalEid(), 0xabcd,
                                        kMultiFragmentPayloadSize, 64, txDoneContext,
                                        /* aRegisterTxDoneCallback */ true,
                                        /* aExpectTxDoneInvoked */ true,
                                        /* aExpectTxDoneSuccess */ true,
                                        /* aExpectEchoReply */ true, kEchoTimeout);

    Log("Step 15: every IPv6 fragment of a multicast datagram carries a valid Hop-by-Hop MPL Option");
    TestFragmentedMulticastCarriesValidHopByHopOption(nexus, leader);

    Log("Step 16: MeshForwarder::Stop() aborts an in-flight IPv6 fragmentation chain");
    TestMeshForwarderStopAbortsInFlightFragmentation(leader, router.Get<Mle::Mle>().GetMeshLocalEid());

    nexus.SaveTestInfo("test_ipv6_fragmentation.json");
}
#endif // OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE

static constexpr uint32_t kStabilizationTime   = 30 * 1000;
static constexpr uint32_t kPropagationTime     = 8 * 1000;
static constexpr uint32_t kFragmentSpacingTime = 300;
static constexpr uint32_t kSedPollPeriod       = 200;

static constexpr uint16_t kMulticastUdpPort     = 12346;
static constexpr uint16_t kMulticastSrcPort     = 54321;
static constexpr uint16_t kMulticastPayloadSize = 1500;
static constexpr uint16_t kRawFrag1PayloadSize  = 800;
#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
static constexpr uint16_t kBoundaryPayloadSize = 1233;
#endif

static const char kOnMeshPrefix[]    = "2001:db8:1::/64";
static const char kRealmLocalMcast[] = "ff03::1234";
static const char kSiteLocalMcast[]  = "ff05::1234";

static uint8_t ComputePatternByte(uint8_t aTag, uint16_t aIndex)
{
    return static_cast<uint8_t>(aTag ^ static_cast<uint8_t>((aIndex * 37u) + (aIndex >> 8)));
}

static void FillPayloadPattern(uint8_t *aBuffer, uint16_t aLength, uint8_t aTag)
{
    for (uint16_t i = 0; i < aLength; i++)
    {
        aBuffer[i] = ComputePatternByte(aTag, i);
    }
}

struct MulticastReceiver
{
    Node        *mNode;
    otUdpSocket  mUdpSocket;
    Ip6::Address mExpectedDst;
    uint8_t      mExpectedTag;
    uint16_t     mExpectedPayloadLen;
    uint32_t     mUdpRxCount;
    uint32_t     mHostRxCount;
    uint32_t     mHostFragRxCount;

    void Init(Node &aNode)
    {
        otSockAddr bindAddr;

        ClearAllBytes(*this);
        mNode = &aNode;

        ClearAllBytes(bindAddr);
        bindAddr.mPort = kMulticastUdpPort;

        SuccessOrQuit(otUdpOpen(mNode, &mUdpSocket, HandleUdpReceive, this));
        SuccessOrQuit(otUdpBind(mNode, &mUdpSocket, &bindAddr, OT_NETIF_THREAD_INTERNAL));

        otIp6SetReceiveFilterEnabled(mNode, false);
        otIp6SetReceiveCallback(mNode, HandleHostIp6Receive, this);
    }

    void Close(void)
    {
        SuccessOrQuit(otUdpClose(mNode, &mUdpSocket));
        mNode->Get<Ip6::Ip6>().SetReceiveCallback(Node::HandleIp6Receive, mNode);
    }

    void ResetExpectation(const Ip6::Address &aExpectedDst, uint8_t aExpectedTag, uint16_t aExpectedPayloadLen)
    {
        mExpectedDst        = aExpectedDst;
        mExpectedTag        = aExpectedTag;
        mExpectedPayloadLen = aExpectedPayloadLen;
        mUdpRxCount         = 0;
        mHostRxCount        = 0;
        mHostFragRxCount    = 0;
    }

    static void HandleUdpReceive(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
    {
        static_cast<MulticastReceiver *>(aContext)->HandleUdpReceive(*AsCoreTypePtr(aMessage),
                                                                     *AsCoreTypePtr(aMessageInfo));
    }

    void HandleUdpReceive(const Message &aMessage, const Ip6::MessageInfo &aMessageInfo)
    {
        uint16_t payloadLen = aMessage.DetermineLengthAfterOffset();

        VerifyOrQuit(aMessageInfo.GetSockAddr() == mExpectedDst);
        VerifyOrQuit(payloadLen == mExpectedPayloadLen);

        for (uint16_t i = 0; i < payloadLen; i++)
        {
            uint8_t byte = 0;

            SuccessOrQuit(aMessage.Read(aMessage.GetOffset() + i, byte));
            VerifyOrQuit(byte == ComputePatternByte(mExpectedTag, i));
        }

        mUdpRxCount++;
    }

    static void HandleHostIp6Receive(otMessage *aMessage, void *aContext)
    {
        OwnedPtr<Message> messagePtr(AsCoreTypePtr(aMessage));

        static_cast<MulticastReceiver *>(aContext)->HandleHostIp6Receive(*messagePtr);
    }

    void HandleHostIp6Receive(const Message &aMessage)
    {
        Ip6::Header header;

        VerifyOrQuit(aMessage.GetLength() <= Ip6::kMaxDatagramLength);
        SuccessOrQuit(header.ParseFrom(aMessage));
        VerifyOrQuit(header.IsValid());

        if (header.GetDestination() == mExpectedDst)
        {
            mHostRxCount++;

            if (header.GetNextHeader() == Ip6::kProtoFragment)
            {
                mHostFragRxCount++;
            }
        }
    }
};

static void ResetReceivers(MulticastReceiver  *aReceivers,
                           uint16_t            aCount,
                           const Ip6::Address &aExpectedDst,
                           uint8_t             aExpectedTag,
                           uint16_t            aExpectedPayloadLen)
{
    for (uint16_t i = 0; i < aCount; i++)
    {
        aReceivers[i].ResetExpectation(aExpectedDst, aExpectedTag, aExpectedPayloadLen);
    }
}

#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
static void SendUdpMulticast(Node               &aSender,
                             otUdpSocket        &aSocket,
                             const Ip6::Address &aDestination,
                             uint16_t            aPayloadLen,
                             uint8_t             aTag,
                             bool                aMulticastLoop)
{
    static constexpr uint16_t kMaxPayloadBuf = 2000;

    uint8_t       payload[kMaxPayloadBuf];
    otMessage    *message;
    otMessageInfo messageInfo;

    VerifyOrQuit(aPayloadLen <= sizeof(payload));
    FillPayloadPattern(payload, aPayloadLen, aTag);

    message = otUdpNewMessage(&aSender, nullptr);
    VerifyOrQuit(message != nullptr);
    SuccessOrQuit(otMessageAppend(message, payload, aPayloadLen));

    ClearAllBytes(messageInfo);
    messageInfo.mPeerAddr      = aDestination;
    messageInfo.mPeerPort      = kMulticastUdpPort;
    messageInfo.mMulticastLoop = aMulticastLoop;

    SuccessOrQuit(otUdpSend(&aSender, &aSocket, message, &messageInfo));
}
#endif // OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE

static Message *BuildIp6FragmentMessage(Node               &aSender,
                                        const Ip6::Address &aSource,
                                        const Ip6::Address &aDestination,
                                        uint8_t             aNextHeader,
                                        const Message      &aUpperPayload,
                                        uint16_t            aOffsetBytes,
                                        uint16_t            aFragPayloadLen,
                                        bool                aMoreFragments,
                                        uint32_t            aIdentification,
                                        bool                aMulticastLoop)
{
    Message            *fragment;
    Ip6::Header         ip6Header;
    Ip6::FragmentHeader fragmentHeader;

    VerifyOrQuit((aOffsetBytes % 8) == 0);

    ip6Header.Clear();
    ip6Header.InitVersionTrafficClassFlow();
    ip6Header.SetPayloadLength(sizeof(fragmentHeader) + aFragPayloadLen);
    ip6Header.SetNextHeader(Ip6::kProtoFragment);
    ip6Header.SetHopLimit(Ip6::kDefaultHopLimit);
    ip6Header.SetSource(aSource);
    ip6Header.SetDestination(aDestination);

    fragmentHeader.Init();
    fragmentHeader.SetNextHeader(aNextHeader);
    fragmentHeader.SetOffset(Ip6::FragmentHeader::BytesToFragmentOffset(aOffsetBytes));
    fragmentHeader.SetIdentification(aIdentification);

    if (aMoreFragments)
    {
        fragmentHeader.SetMoreFlag();
    }

    fragment = aSender.Get<MessagePool>().Allocate(Message::kTypeIp6);
    VerifyOrQuit(fragment != nullptr);
    SuccessOrQuit(fragment->SetPriority(Message::kPriorityNormal));
    SuccessOrQuit(fragment->Append(ip6Header));
    SuccessOrQuit(fragment->Append(fragmentHeader));
    SuccessOrQuit(fragment->AppendBytesFromMessage(aUpperPayload, aOffsetBytes, aFragPayloadLen));
    otMessageSetMulticastLoopEnabled(fragment, aMulticastLoop);

    return fragment;
}

static void SendRawFragmentedUdpMulticast(Core               &aNexus,
                                          Node               &aSender,
                                          const Ip6::Address &aSource,
                                          const Ip6::Address &aDestination,
                                          uint16_t            aPayloadLen,
                                          uint8_t             aTag,
                                          uint32_t            aIdentification,
                                          bool                aMulticastLoop)
{
    static constexpr uint16_t kMaxPayloadBuf = 2000;

    uint8_t        payload[kMaxPayloadBuf];
    Message       *udpMessage;
    Message       *frag1;
    Message       *frag2;
    Ip6::UdpHeader udpHeader;
    uint16_t       totalUdpLen;
    uint16_t       frag2Len;

    VerifyOrQuit(aPayloadLen <= sizeof(payload));
    FillPayloadPattern(payload, aPayloadLen, aTag);

    totalUdpLen = sizeof(udpHeader) + aPayloadLen;
    VerifyOrQuit(totalUdpLen > kRawFrag1PayloadSize);
    frag2Len = totalUdpLen - kRawFrag1PayloadSize;

    udpHeader.Clear();
    udpHeader.SetSourcePort(kMulticastSrcPort);
    udpHeader.SetDestinationPort(kMulticastUdpPort);
    udpHeader.SetLength(totalUdpLen);

    udpMessage = aSender.Get<MessagePool>().Allocate(Message::kTypeOther);
    VerifyOrQuit(udpMessage != nullptr);
    SuccessOrQuit(udpMessage->Append(udpHeader));
    SuccessOrQuit(udpMessage->AppendBytes(payload, aPayloadLen));
    Checksum::UpdateMessageChecksum(*udpMessage, aSource, aDestination, Ip6::kProtoUdp);

    frag1 = BuildIp6FragmentMessage(aSender, aSource, aDestination, Ip6::kProtoUdp, *udpMessage, /* aOffsetBytes */ 0,
                                    kRawFrag1PayloadSize, /* aMoreFragments */ true, aIdentification, aMulticastLoop);
    SuccessOrQuit(otIp6Send(&aSender, frag1));

    // Space fragments beyond the MPL Trickle interval so multi-hop routers forward them in order.
    aNexus.AdvanceTime(kFragmentSpacingTime);

    frag2 = BuildIp6FragmentMessage(aSender, aSource, aDestination, Ip6::kProtoUdp, *udpMessage, kRawFrag1PayloadSize,
                                    frag2Len, /* aMoreFragments */ false, aIdentification, aMulticastLoop);
    SuccessOrQuit(otIp6Send(&aSender, frag2));

    udpMessage->Free();
}

void TestMulticastFragmentation(void)
{
    /**
     * Test IPv6 Multicast Fragmentation and Reassembly
     *
     * Topology:
     *   SED_Leader <-> Leader <-> Router1 <-> Router2 <-> MED
     *                                               \ <-> SED
     *
     * Validates locally originated (`otUdpSend` / `SendDatagram` -> `FragmentDatagram`)
     * and raw-injected (`otIp6Send` / `SendRaw`) fragmented multicast datagrams (> 1280 bytes)
     * for both realm-local (`ff03::1234`) and larger-than-realm-local (`ff05::1234`) scopes.
     */

    Core              nexus;
    Node             &leader    = nexus.CreateNode();
    Node             &router1   = nexus.CreateNode();
    Node             &router2   = nexus.CreateNode();
    Node             &med       = nexus.CreateNode();
    Node             &sed       = nexus.CreateNode();
    Node             &sedLeader = nexus.CreateNode();
    Ip6::Address      realmMcast;
    Ip6::Address      siteMcast;
    MulticastReceiver receivers[6];
    uint16_t          numReceivers = GetArrayLength(receivers);

    MulticastReceiver &leaderRx    = receivers[0];
    MulticastReceiver &router1Rx   = receivers[1];
    MulticastReceiver &router2Rx   = receivers[2];
    MulticastReceiver &medRx       = receivers[3];
    MulticastReceiver &sedRx       = receivers[4];
    MulticastReceiver &sedLeaderRx = receivers[5];

    leader.SetName("LEADER");
    router1.SetName("ROUTER_1");
    router2.SetName("ROUTER_2");
    med.SetName("MED");
    sed.SetName("SED");
    sedLeader.SetName("SED_LDR");

    SuccessOrQuit(realmMcast.FromString(kRealmLocalMcast));
    SuccessOrQuit(siteMcast.FromString(kSiteLocalMcast));

    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    Log("Multicast Frag Step 0: Form multi-hop topology and subscribe all nodes to ff03::1234 and ff05::1234");

    AllowLinkBetween(leader, router1);
    AllowLinkBetween(leader, sedLeader);
    AllowLinkBetween(router1, router2);
    AllowLinkBetween(router2, med);
    AllowLinkBetween(router2, sed);

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router1.Join(leader, Node::kAsFtd);
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router1.Get<Mle::Mle>().IsRouter());

    router2.Join(router1, Node::kAsFtd);
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router2.Get<Mle::Mle>().IsRouter());

    med.Join(router2, Node::kAsMed);
    sed.Join(router2, Node::kAsSed);
    sedLeader.Join(leader, Node::kAsSed);

    SuccessOrQuit(sed.Get<DataPollSender>().SetExternalPollPeriod(kSedPollPeriod));
    SuccessOrQuit(sedLeader.Get<DataPollSender>().SetExternalPollPeriod(kSedPollPeriod));

    {
        NetworkData::OnMeshPrefixConfig prefixConfig;

        prefixConfig.Clear();
        SuccessOrQuit(prefixConfig.GetPrefix().FromString(kOnMeshPrefix));
        prefixConfig.mPreferred    = true;
        prefixConfig.mSlaac        = true;
        prefixConfig.mOnMesh       = true;
        prefixConfig.mDefaultRoute = true;
        prefixConfig.mStable       = true;
        SuccessOrQuit(leader.Get<NetworkData::Local>().AddOnMeshPrefix(prefixConfig));
        leader.Get<NetworkData::Notifier>().HandleServerDataUpdated();
    }

    nexus.AdvanceTime(kStabilizationTime);

    VerifyOrQuit(med.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(sed.Get<Mle::Mle>().IsChild());
    VerifyOrQuit(sedLeader.Get<Mle::Mle>().IsChild());

    {
        Node *allNodes[] = {&leader, &router1, &router2, &med, &sed, &sedLeader};

        for (uint16_t i = 0; i < numReceivers; i++)
        {
            SuccessOrQuit(allNodes[i]->Get<ThreadNetif>().SubscribeExternalMulticast(realmMcast));
            SuccessOrQuit(allNodes[i]->Get<ThreadNetif>().SubscribeExternalMulticast(siteMcast));
            receivers[i].Init(*allNodes[i]);
        }
    }

    nexus.AdvanceTime(kPropagationTime);

#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    Log("Multicast Frag Step 1a: otUdpSend 1500B to ff03::1234 from Leader (mMulticastLoop = false)");
    ResetReceivers(receivers, numReceivers, realmMcast, 0x21, kMulticastPayloadSize);
    SendUdpMulticast(leader, leaderRx.mUdpSocket, realmMcast, kMulticastPayloadSize, 0x21, /* aMulticastLoop */ false);
    nexus.AdvanceTime(kPropagationTime);
    VerifyOrQuit(leaderRx.mUdpRxCount == 0);
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 1);

    Log("Multicast Frag Step 1b: otUdpSend 1500B to ff03::1234 from Leader (mMulticastLoop = true)");
    ResetReceivers(receivers, numReceivers, realmMcast, 0x22, kMulticastPayloadSize);
    SendUdpMulticast(leader, leaderRx.mUdpSocket, realmMcast, kMulticastPayloadSize, 0x22, /* aMulticastLoop */ true);
    nexus.AdvanceTime(kPropagationTime);
    VerifyOrQuit(leaderRx.mUdpRxCount == 1);
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 1);

    Log("Multicast Frag Step 1c: otUdpSend 1500B to ff03::1234 from Router2 (mMulticastLoop = false)");
    ResetReceivers(receivers, numReceivers, realmMcast, 0x23, kMulticastPayloadSize);
    SendUdpMulticast(router2, router2Rx.mUdpSocket, realmMcast, kMulticastPayloadSize, 0x23,
                     /* aMulticastLoop */ false);
    nexus.AdvanceTime(kPropagationTime);
    VerifyOrQuit(router2Rx.mUdpRxCount == 0);
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mUdpRxCount == 1);
    VerifyOrQuit(sedRx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mHostRxCount == 2);
    VerifyOrQuit(medRx.mHostFragRxCount == 2);

    Log("Multicast Frag Step 1d: otUdpSend 1500B to ff03::1234 from Router2 (mMulticastLoop = true)");
    ResetReceivers(receivers, numReceivers, realmMcast, 0x24, kMulticastPayloadSize);
    SendUdpMulticast(router2, router2Rx.mUdpSocket, realmMcast, kMulticastPayloadSize, 0x24, /* aMulticastLoop */ true);
    nexus.AdvanceTime(kPropagationTime);
    VerifyOrQuit(router2Rx.mUdpRxCount == 1);
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mUdpRxCount == 1);
    VerifyOrQuit(sedRx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mHostRxCount == 2);
    VerifyOrQuit(medRx.mHostFragRxCount == 2);

    Log("Multicast Frag Step 1e: otUdpSend 1233B (1281B IPv6 boundary) to ff03::1234 from Router2");
    ResetReceivers(receivers, numReceivers, realmMcast, 0x25, kBoundaryPayloadSize);
    SendUdpMulticast(router2, router2Rx.mUdpSocket, realmMcast, kBoundaryPayloadSize, 0x25, /* aMulticastLoop */ false);
    nexus.AdvanceTime(kPropagationTime);
    VerifyOrQuit(router2Rx.mUdpRxCount == 0);
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mUdpRxCount == 1);
    VerifyOrQuit(sedRx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mHostRxCount == 2);
    VerifyOrQuit(medRx.mHostFragRxCount == 2);

    Log("Multicast Frag Step 2a: otUdpSend 1500B to ff05::1234 from Leader (mMulticastLoop = false)");
    ResetReceivers(receivers, numReceivers, siteMcast, 0x31, kMulticastPayloadSize);
    SendUdpMulticast(leader, leaderRx.mUdpSocket, siteMcast, kMulticastPayloadSize, 0x31, /* aMulticastLoop */ false);
    nexus.AdvanceTime(kPropagationTime);
    VerifyOrQuit(leaderRx.mUdpRxCount == 0);
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 1);

    Log("Multicast Frag Step 2b: otUdpSend 1500B to ff05::1234 from Leader (mMulticastLoop = true)");
    ResetReceivers(receivers, numReceivers, siteMcast, 0x32, kMulticastPayloadSize);
    SendUdpMulticast(leader, leaderRx.mUdpSocket, siteMcast, kMulticastPayloadSize, 0x32, /* aMulticastLoop */ true);
    nexus.AdvanceTime(kPropagationTime);
    VerifyOrQuit(leaderRx.mUdpRxCount == 1);
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 1);

    Log("Multicast Frag Step 2c: otUdpSend 1500B to ff05::1234 from Router2 (mMulticastLoop = true)");
    ResetReceivers(receivers, numReceivers, siteMcast, 0x33, kMulticastPayloadSize);
    SendUdpMulticast(router2, router2Rx.mUdpSocket, siteMcast, kMulticastPayloadSize, 0x33, /* aMulticastLoop */ true);
    nexus.AdvanceTime(kPropagationTime);
    VerifyOrQuit(router2Rx.mUdpRxCount == 1);
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mUdpRxCount == 1);
    VerifyOrQuit(sedRx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mHostRxCount == 2);
    VerifyOrQuit(medRx.mHostFragRxCount == 2);

    Log("Multicast Frag Step 2d: otUdpSend 1233B (1281B IPv6 boundary) to ff05::1234 from Router2");
    ResetReceivers(receivers, numReceivers, siteMcast, 0x34, kBoundaryPayloadSize);
    SendUdpMulticast(router2, router2Rx.mUdpSocket, siteMcast, kBoundaryPayloadSize, 0x34, /* aMulticastLoop */ false);
    nexus.AdvanceTime(kPropagationTime);
    VerifyOrQuit(router2Rx.mUdpRxCount == 0);
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mUdpRxCount == 1);
    VerifyOrQuit(sedRx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mHostRxCount == 2);
    VerifyOrQuit(medRx.mHostFragRxCount == 2);
#endif // OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE

    Log("Multicast Frag Step 3a: Multi-hop SendRaw 2-fragment 1500B to ff03::1234 (mMulticastLoop = false)");
    ResetReceivers(receivers, numReceivers, realmMcast, 0x41, kMulticastPayloadSize);
    SendRawFragmentedUdpMulticast(nexus, leader, leader.Get<Mle::Mle>().GetMeshLocalEid(), realmMcast,
                                  kMulticastPayloadSize, 0x41, 0x41000001, /* aMulticastLoop */ false);
    nexus.AdvanceTime(kPropagationTime);
    VerifyOrQuit(leaderRx.mUdpRxCount == 0);
#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(router2Rx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mUdpRxCount == 1);
    VerifyOrQuit(sedRx.mUdpRxCount == 1);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 1);
#else
    VerifyOrQuit(router1Rx.mUdpRxCount == 0);
    VerifyOrQuit(router2Rx.mUdpRxCount == 0);
    VerifyOrQuit(medRx.mUdpRxCount == 0);
    VerifyOrQuit(sedRx.mUdpRxCount == 0);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 0);
#endif
    VerifyOrQuit(medRx.mHostRxCount == 2);
    VerifyOrQuit(medRx.mHostFragRxCount == 2);

    Log("Multicast Frag Step 3b: Multi-hop SendRaw 2-fragment 1500B to ff03::1234 (mMulticastLoop = true)");
    ResetReceivers(receivers, numReceivers, realmMcast, 0x42, kMulticastPayloadSize);
    SendRawFragmentedUdpMulticast(nexus, leader, leader.Get<Mle::Mle>().GetMeshLocalEid(), realmMcast,
                                  kMulticastPayloadSize, 0x42, 0x42000002, /* aMulticastLoop */ true);
    nexus.AdvanceTime(kPropagationTime);
#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    VerifyOrQuit(leaderRx.mUdpRxCount == 1);
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(router2Rx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mUdpRxCount == 1);
    VerifyOrQuit(sedRx.mUdpRxCount == 1);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 1);
#else
    VerifyOrQuit(leaderRx.mUdpRxCount == 0);
    VerifyOrQuit(router1Rx.mUdpRxCount == 0);
    VerifyOrQuit(router2Rx.mUdpRxCount == 0);
    VerifyOrQuit(medRx.mUdpRxCount == 0);
    VerifyOrQuit(sedRx.mUdpRxCount == 0);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 0);
    VerifyOrQuit(medRx.mHostFragRxCount == 2);
#endif

    Log("Multicast Frag Step 3c: Multi-hop SendRaw 2-fragment 1500B to ff05::1234 (mMulticastLoop = false)");
    ResetReceivers(receivers, numReceivers, siteMcast, 0x43, kMulticastPayloadSize);
    SendRawFragmentedUdpMulticast(nexus, leader, leader.FindGlobalAddress(), siteMcast, kMulticastPayloadSize, 0x43,
                                  0x43000003, /* aMulticastLoop */ false);
    nexus.AdvanceTime(kPropagationTime);
    VerifyOrQuit(leaderRx.mUdpRxCount == 0);
#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(router2Rx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mUdpRxCount == 1);
    VerifyOrQuit(sedRx.mUdpRxCount == 1);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 1);
#else
    VerifyOrQuit(router1Rx.mUdpRxCount == 0);
    VerifyOrQuit(router2Rx.mUdpRxCount == 0);
    VerifyOrQuit(medRx.mUdpRxCount == 0);
    VerifyOrQuit(sedRx.mUdpRxCount == 0);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 0);
#endif
    VerifyOrQuit(medRx.mHostRxCount == 2);
    VerifyOrQuit(medRx.mHostFragRxCount == 2);

    Log("Multicast Frag Step 3d: Multi-hop SendRaw 2-fragment 1500B to ff05::1234 (mMulticastLoop = true)");
    ResetReceivers(receivers, numReceivers, siteMcast, 0x44, kMulticastPayloadSize);
    SendRawFragmentedUdpMulticast(nexus, leader, leader.FindGlobalAddress(), siteMcast, kMulticastPayloadSize, 0x44,
                                  0x44000004, /* aMulticastLoop */ true);
    nexus.AdvanceTime(kPropagationTime);
#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    VerifyOrQuit(leaderRx.mUdpRxCount == 1);
    VerifyOrQuit(router1Rx.mUdpRxCount == 1);
    VerifyOrQuit(router2Rx.mUdpRxCount == 1);
    VerifyOrQuit(medRx.mUdpRxCount == 1);
    VerifyOrQuit(sedRx.mUdpRxCount == 1);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 1);
#else
    VerifyOrQuit(leaderRx.mUdpRxCount == 0);
    VerifyOrQuit(router1Rx.mUdpRxCount == 0);
    VerifyOrQuit(router2Rx.mUdpRxCount == 0);
    VerifyOrQuit(medRx.mUdpRxCount == 0);
    VerifyOrQuit(sedRx.mUdpRxCount == 0);
    VerifyOrQuit(sedLeaderRx.mUdpRxCount == 0);
    VerifyOrQuit(medRx.mHostFragRxCount == 2);
#endif

    Log("Multicast Frag Step 4a: Subscribed router drops disallowed ICMPv6 multicast first fragment");
    {
        static const uint8_t kIcmpBody[8] = {0};

        const Ip6::Address &srcAddr = leader.Get<Mle::Mle>().GetMeshLocalEid();
        Ip6::Icmp6Header    icmpHeader;
        Message            *icmpMessage;
        Message            *frag;

        ResetReceivers(receivers, numReceivers, realmMcast, 0x51, 0);

        icmpHeader.Clear();
        icmpHeader.SetType(Ip6::Icmp6Header::kTypeNeighborSolicit);

        icmpMessage = leader.Get<MessagePool>().Allocate(Message::kTypeOther);
        VerifyOrQuit(icmpMessage != nullptr);
        SuccessOrQuit(icmpMessage->Append(icmpHeader));
        SuccessOrQuit(icmpMessage->AppendBytes(kIcmpBody, sizeof(kIcmpBody)));
        Checksum::UpdateMessageChecksum(*icmpMessage, srcAddr, realmMcast, Ip6::kProtoIcmp6);

        frag = BuildIp6FragmentMessage(leader, srcAddr, realmMcast, Ip6::kProtoIcmp6, *icmpMessage,
                                       /* aOffsetBytes */ 0, sizeof(icmpHeader) + sizeof(kIcmpBody),
                                       /* aMoreFragments */ true, 0x51000001, /* aMulticastLoop */ true);
        VerifyOrQuit(otIp6Send(&leader, frag) == OT_ERROR_DROP);
        icmpMessage->Free();

        nexus.AdvanceTime(kPropagationTime);
        VerifyOrQuit(medRx.mHostFragRxCount == 0);
    }

    Log("Multicast Frag Step 4b: Subscribed router forwards allowed ICMPv6 first fragment and 4B last fragment");
    {
        static constexpr uint16_t kFrag1Len        = 16;
        static constexpr uint16_t kShortFrag2Len   = 4;
        static const uint8_t      kEchoPayload[12] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
                                                      0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc};

        const Ip6::Address &srcAddr = leader.Get<Mle::Mle>().GetMeshLocalEid();
        Ip6::Icmp6Header    icmpHeader;
        Message            *icmpMessage;
        Message            *frag1;
        Message            *frag2;

        ResetReceivers(receivers, numReceivers, realmMcast, 0x52, 0);

        icmpHeader.Clear();
        icmpHeader.SetType(Ip6::Icmp6Header::kTypeEchoRequest);

        icmpMessage = leader.Get<MessagePool>().Allocate(Message::kTypeOther);
        VerifyOrQuit(icmpMessage != nullptr);
        SuccessOrQuit(icmpMessage->Append(icmpHeader));
        SuccessOrQuit(icmpMessage->AppendBytes(kEchoPayload, sizeof(kEchoPayload)));
        Checksum::UpdateMessageChecksum(*icmpMessage, srcAddr, realmMcast, Ip6::kProtoIcmp6);

        frag1 = BuildIp6FragmentMessage(leader, srcAddr, realmMcast, Ip6::kProtoIcmp6, *icmpMessage,
                                        /* aOffsetBytes */ 0, kFrag1Len, /* aMoreFragments */ true, 0x52000002,
                                        /* aMulticastLoop */ true);
        SuccessOrQuit(otIp6Send(&leader, frag1));

        nexus.AdvanceTime(kFragmentSpacingTime);

        frag2 = BuildIp6FragmentMessage(leader, srcAddr, realmMcast, Ip6::kProtoIcmp6, *icmpMessage, kFrag1Len,
                                        kShortFrag2Len, /* aMoreFragments */ false, 0x52000002,
                                        /* aMulticastLoop */ true);
        SuccessOrQuit(otIp6Send(&leader, frag2));
        icmpMessage->Free();

        nexus.AdvanceTime(kPropagationTime);
        VerifyOrQuit(router1Rx.mHostFragRxCount == 2);
        VerifyOrQuit(medRx.mHostFragRxCount == 2);
    }

    Log("Multicast Frag Step 4c: Atomic fragment (offset = 0, M = 0) delivered locally and forwarded");
    {
        static constexpr uint16_t kAtomicPayloadSize = 32;

        const Ip6::Address &srcAddr = leader.Get<Mle::Mle>().GetMeshLocalEid();
        uint8_t             payload[kAtomicPayloadSize];
        Ip6::UdpHeader      udpHeader;
        Message            *udpMessage;
        Message            *atomicFrag;

        ResetReceivers(receivers, numReceivers, realmMcast, 0x53, kAtomicPayloadSize);
        FillPayloadPattern(payload, kAtomicPayloadSize, 0x53);

        udpHeader.Clear();
        udpHeader.SetSourcePort(kMulticastSrcPort);
        udpHeader.SetDestinationPort(kMulticastUdpPort);
        udpHeader.SetLength(sizeof(udpHeader) + kAtomicPayloadSize);

        udpMessage = leader.Get<MessagePool>().Allocate(Message::kTypeOther);
        VerifyOrQuit(udpMessage != nullptr);
        SuccessOrQuit(udpMessage->Append(udpHeader));
        SuccessOrQuit(udpMessage->AppendBytes(payload, kAtomicPayloadSize));
        Checksum::UpdateMessageChecksum(*udpMessage, srcAddr, realmMcast, Ip6::kProtoUdp);

        atomicFrag = BuildIp6FragmentMessage(leader, srcAddr, realmMcast, Ip6::kProtoUdp, *udpMessage,
                                             /* aOffsetBytes */ 0, sizeof(udpHeader) + kAtomicPayloadSize,
                                             /* aMoreFragments */ false, 0x53000003, /* aMulticastLoop */ true);
        SuccessOrQuit(otIp6Send(&leader, atomicFrag));
        udpMessage->Free();

        nexus.AdvanceTime(kPropagationTime);
        VerifyOrQuit(leaderRx.mUdpRxCount == 1);
        VerifyOrQuit(router1Rx.mUdpRxCount == 1);
        VerifyOrQuit(router2Rx.mUdpRxCount == 1);
        VerifyOrQuit(medRx.mUdpRxCount == 1);
        VerifyOrQuit(sedRx.mUdpRxCount == 1);
        VerifyOrQuit(sedLeaderRx.mUdpRxCount == 1);
    }

    for (uint16_t i = 0; i < numReceivers; i++)
    {
        receivers[i].Close();
    }
}

} // namespace Nexus
} // namespace ot

int main(void)
{
#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    ot::Nexus::TestIPv6Fragmentation();
#endif
    ot::Nexus::TestMulticastFragmentation();
    printf("All tests passed\n");
    return 0;
}
