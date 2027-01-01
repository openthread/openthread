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

#include "net/tcp6_buffer.hpp"
#include "platform/nexus_core.hpp"
#include "platform/nexus_node.hpp"

#define OT_NEXUS_FIXED_MESSAGE_POOL \
    (!OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT)

namespace ot {
namespace Nexus {

#if OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE

static constexpr uint16_t kBufferDataSize = Buffer::kSize - sizeof(otMessageBuffer);

static uint16_t GetCurrentUsedBuffers(Node &aNode)
{
    Instance::BufferInfo bufferInfo;

#if OT_NEXUS_FIXED_MESSAGE_POOL
    aNode.GetBufferInfo(bufferInfo);
    VerifyOrQuit(bufferInfo.mTotalBuffers == OPENTHREAD_CONFIG_NUM_MESSAGE_BUFFERS);
    VerifyOrQuit(bufferInfo.mFreeBuffers <= bufferInfo.mTotalBuffers);

    return static_cast<uint16_t>(bufferInfo.mTotalBuffers - bufferInfo.mFreeBuffers);
#else
    aNode.ResetBufferInfo();
    aNode.GetBufferInfo(bufferInfo);

    return bufferInfo.mMaxUsedBuffers;
#endif
}

static void FillPattern(uint8_t *aBuffer, uint16_t aLength, uint8_t aSeed)
{
    for (uint16_t i = 0; i < aLength; i++)
    {
        aBuffer[i] = static_cast<uint8_t>((i * 41u + aSeed) & 0xffu);
    }
}

static void TestSingleNodeQuotaAndSendBuffers(void)
{
    static constexpr uint16_t kPayloadLen = (kBufferDataSize * 6 > 1024) ? (kBufferDataSize * 6) : 1024;
    static constexpr uint16_t kMinSendCap = static_cast<uint16_t>(kBufferDataSize * 32);

    Core               nexus;
    Node              &node = nexus.CreateNode();
    MessagePool       &pool = node.Get<MessagePool>();
    Ip6::TcpSendBuffer sendBuf1;
    Ip6::TcpSendBuffer sendBuf2;
    uint8_t            txData[kPayloadLen];
    uint8_t            verifyBuf[kPayloadLen];
    uint16_t           baselineUsed;
    uint16_t           written = 0;
    uint16_t           sendCap = kMinSendCap;

    Log("---------------------------------------------------------------------------------------");
    Log("TestSingleNodeQuotaAndSendBuffers()");

    nexus.AdvanceTime(0);
    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    FillPattern(txData, sizeof(txData), 0x19);

    baselineUsed = GetCurrentUsedBuffers(node);

#if OT_NEXUS_FIXED_MESSAGE_POOL
    sendCap = static_cast<uint16_t>(
        Min<uint32_t>(Ip6::TcpSendBuffer::kMaxCapacity,
                      Max<uint32_t>(kMinSendCap, static_cast<uint32_t>(pool.GetTotalBufferCount()) * kBufferDataSize)));
#endif

    sendBuf1.Init(sendCap);
    sendBuf2.Init(sendCap);

#if OT_NEXUS_FIXED_MESSAGE_POOL
    {
        uint16_t total = pool.GetTotalBufferCount();
        uint16_t percentLimit =
            static_cast<uint16_t>((static_cast<uint32_t>(total) * MessagePool::kTcpMaxBufferPercent) / 100);
        uint16_t reservedLimit = static_cast<uint16_t>(total - Min(total, MessagePool::kTcpMinReservedBuffers));
        uint16_t expectedLimit = Min(percentLimit, reservedLimit);

        VerifyOrQuit(pool.GetTcpBufferLimit() == expectedLimit);
        VerifyOrQuit(expectedLimit > 0);

        while (pool.GetAvailableTcpBufferCount() > 0)
        {
            Error err = sendBuf1.AppendBytes(node, txData, 300, written);

            if (err != kErrorNone)
            {
                break;
            }

            VerifyOrQuit(written > 0);
        }

        IgnoreError(sendBuf1.AppendBytes(node, txData, kBufferDataSize, written));

        VerifyOrQuit(pool.GetAvailableTcpBufferCount() == 0);
        VerifyOrQuit(pool.GetTcpBufferCount() <= expectedLimit);
        VerifyOrQuit(pool.GetTcpBufferCount() == sendBuf1.GetBufferCount() + sendBuf2.GetBufferCount());
        VerifyOrQuit(pool.GetFreeBufferCount() >= MessagePool::kTcpMinReservedBuffers);

        VerifyOrQuit(sendBuf2.AppendBytes(node, txData, 200, written) == kErrorNoBufs);
        VerifyOrQuit(written == 0);

        sendBuf1.AdvanceUna(sendBuf1.GetQueuedBytes());
        VerifyOrQuit(sendBuf1.IsEmpty());
        VerifyOrQuit(sendBuf1.GetBufferCount() == 0);
        VerifyOrQuit(pool.GetAvailableTcpBufferCount() > 0);

        SuccessOrQuit(sendBuf2.AppendBytes(node, txData, 300, written));
        VerifyOrQuit(written == 300);
        SuccessOrQuit(sendBuf2.Read(0, verifyBuf, 300));
        VerifyOrQuit(memcmp(verifyBuf, txData, 300) == 0);
    }
#else
    {
        SuccessOrQuit(sendBuf1.AppendBytes(node, txData, kPayloadLen, written));
        VerifyOrQuit(written == kPayloadLen);
        SuccessOrQuit(sendBuf1.Read(0, verifyBuf, kPayloadLen));
        VerifyOrQuit(memcmp(verifyBuf, txData, kPayloadLen) == 0);

        sendBuf1.AdvanceUna(kPayloadLen);
        VerifyOrQuit(sendBuf1.IsEmpty());
    }
#endif // OT_NEXUS_FIXED_MESSAGE_POOL

    sendBuf1.Free();
    sendBuf2.Free();

    VerifyOrQuit(pool.GetTcpBufferCount() == 0);
    VerifyOrQuit(GetCurrentUsedBuffers(node) == baselineUsed);
}

#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

static constexpr uint32_t kFormNetworkTime     = 13 * 1000;
static constexpr uint32_t kAttachToRouterTime  = 200 * 1000;
static constexpr uint32_t kCoapCacheExpireTime = 260 * 1000;
static constexpr uint32_t kMleMaintenanceTime  = 35 * 1000;
static constexpr uint32_t kSettleTime          = 5 * 1000;

static void TestSaturatedTcpBuffersPreserveThreadControlPlane(void)
{
    static constexpr uint16_t kBufLen     = kBufferDataSize * 6;
    static constexpr uint16_t kMinSendCap = static_cast<uint16_t>(kBufferDataSize * 32);

    Core               nexus;
    Node              &leader = nexus.CreateNode();
    Node              &router = nexus.CreateNode();
    MessagePool       &pool   = router.Get<MessagePool>();
    Ip6::TcpSendBuffer sendBuf;
    uint8_t            txData[kBufLen];
    uint16_t           leaderBaseline;
    uint16_t           routerBaseline;
    uint16_t           written = 0;
    uint16_t           sendCap = kMinSendCap;

    Log("---------------------------------------------------------------------------------------");
    Log("TestSaturatedTcpBuffersPreserveThreadControlPlane()");

    leader.SetName("LEADER");
    router.SetName("ROUTER");

    AllowLinkBetween(leader, router);
    nexus.AdvanceTime(0);
    SuccessOrQuit(Instance::SetGlobalLogLevel(kLogLevelNote));

    leader.Form();
    nexus.AdvanceTime(kFormNetworkTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());

    router.Join(leader);
    nexus.AdvanceTime(kAttachToRouterTime);
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());

    // Prime AddressResolver cache and let TMF CoAP cached responses expire for a clean 0-buffer baseline.
    nexus.SendAndVerifyEchoRequest(router, leader.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.SendAndVerifyEchoRequest(leader, router.Get<Mle::Mle>().GetMeshLocalEid());
    nexus.AdvanceTime(kCoapCacheExpireTime);

    leaderBaseline = GetCurrentUsedBuffers(leader);
    routerBaseline = GetCurrentUsedBuffers(router);
    VerifyOrQuit(leaderBaseline == 0);
    VerifyOrQuit(routerBaseline == 0);

    FillPattern(txData, sizeof(txData), 0x2b);

#if OT_NEXUS_FIXED_MESSAGE_POOL
    sendCap = static_cast<uint16_t>(
        Min<uint32_t>(Ip6::TcpSendBuffer::kMaxCapacity,
                      Max<uint32_t>(kMinSendCap, static_cast<uint32_t>(pool.GetTotalBufferCount()) * kBufferDataSize)));
#endif

    sendBuf.Init(sendCap);

    while (sendBuf.GetFreeBytes() > 0)
    {
        uint16_t piece = Min<uint16_t>(sizeof(txData), sendBuf.GetFreeBytes());

        if (sendBuf.AppendBytes(router, txData, piece, written) != kErrorNone)
        {
            break;
        }

        if (written < piece)
        {
            break;
        }
    }

    VerifyOrQuit(pool.GetTcpBufferCount() == sendBuf.GetBufferCount());
    VerifyOrQuit(pool.GetTcpBufferCount() > 0);

#if OT_NEXUS_FIXED_MESSAGE_POOL
    VerifyOrQuit(pool.GetAvailableTcpBufferCount() == 0);
    VerifyOrQuit(pool.GetTcpBufferCount() <= pool.GetTcpBufferLimit());
    VerifyOrQuit(pool.GetFreeBufferCount() >= MessagePool::kTcpMinReservedBuffers);
#endif

    Log("Verify bidirectional ICMPv6 Echo and MLE maintenance while TCP buffers are saturated");
    for (uint8_t i = 0; i < 3; i++)
    {
        nexus.SendAndVerifyEchoRequest(router, leader.Get<Mle::Mle>().GetMeshLocalEid(), 128);
        nexus.SendAndVerifyEchoRequest(leader, router.Get<Mle::Mle>().GetMeshLocalEid(), 128);
    }

    nexus.AdvanceTime(kMleMaintenanceTime);
    VerifyOrQuit(leader.Get<Mle::Mle>().IsLeader());
    VerifyOrQuit(router.Get<Mle::Mle>().IsRouter());
    nexus.SendAndVerifyEchoRequest(router, leader.Get<Mle::Mle>().GetMeshLocalEid(), 256);

#if OT_NEXUS_FIXED_MESSAGE_POOL
    {
        MessageQueue heldQueue;

        while (pool.GetFreeBufferCount() > MessagePool::kTcpMinReservedBuffers)
        {
            OwnedPtr<Message> msg;

            SuccessOrQuit(pool.Allocate(Message::kTypeOther, msg));
            heldQueue.Enqueue(*msg.Release());
        }

        VerifyOrQuit(pool.GetAvailableTcpBufferCount() == 0);
        VerifyOrQuit(sendBuf.AppendBytes(router, txData, kBufferDataSize, written) == kErrorNoBufs);
        VerifyOrQuit(written == 0);

        nexus.SendAndVerifyEchoRequest(router, leader.Get<Mle::Mle>().GetMeshLocalEid(), 64);
        nexus.SendAndVerifyEchoRequest(leader, router.Get<Mle::Mle>().GetMeshLocalEid(), 64);

        heldQueue.DequeueAndFreeAll();
    }
#endif // OT_NEXUS_FIXED_MESSAGE_POOL

    sendBuf.AdvanceUna(sendBuf.GetQueuedBytes());
    VerifyOrQuit(sendBuf.IsEmpty());
    VerifyOrQuit(sendBuf.GetBufferCount() == 0);
    VerifyOrQuit(pool.GetTcpBufferCount() == 0);

    sendBuf.Free();

    nexus.AdvanceTime(kSettleTime);
    VerifyOrQuit(GetCurrentUsedBuffers(leader) == leaderBaseline);
    VerifyOrQuit(GetCurrentUsedBuffers(router) == routerBaseline);
}

#endif // OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE

#endif // OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE

} // namespace Nexus
} // namespace ot

int main(void)
{
#if OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
    ot::Nexus::TestSingleNodeQuotaAndSendBuffers();
#if OPENTHREAD_CONFIG_RADIO_LINK_IEEE_802_15_4_ENABLE
    ot::Nexus::TestSaturatedTcpBuffersPreserveThreadControlPlane();
#endif
#endif

    printf("All tests passed\n");
    return 0;
}
