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

#include <openthread/config.h>

#include "test_platform.h"
#include "test_util.hpp"

#include <stdio.h>
#include <string.h>

#include "common/message.hpp"
#include "common/num_utils.hpp"
#include "common/numeric_limits.hpp"
#include "common/owned_ptr.hpp"
#include "instance/instance.hpp"
#include "net/tcp6_buffer.hpp"

#define OT_TEST_FIXED_MESSAGE_POOL \
    (!OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT)

namespace ot {

#if OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE

static constexpr uint16_t kBufferDataSize = Buffer::kSize - sizeof(otMessageBuffer);

static void FillPattern(uint8_t *aBuffer, uint16_t aLength, uint8_t aSeed)
{
    for (uint16_t i = 0; i < aLength; i++)
    {
        aBuffer[i] = static_cast<uint8_t>((i * 29u + aSeed) & 0xffu);
    }
}

#if OT_TEST_FIXED_MESSAGE_POOL
static void DrainPoolToFreeCount(Instance &aInstance, MessageQueue &aHeldQueue, uint16_t aTargetFree)
{
    while (aInstance.Get<MessagePool>().GetFreeBufferCount() > aTargetFree)
    {
        OwnedPtr<Message> msg;

        SuccessOrQuit(aInstance.Get<MessagePool>().Allocate(Message::kTypeOther, msg));
        aHeldQueue.Enqueue(*msg.Release());
    }
}
#endif

static void TestMessagePoolTcpQuota(void)
{
    Instance    *instance = testInitInstance();
    MessagePool &pool     = instance->Get<MessagePool>();
    uint16_t     limit;

    printf("TestMessagePoolTcpQuota\n");

    VerifyOrQuit(instance != nullptr);
    VerifyOrQuit(pool.GetTcpBufferCount() == 0);

    limit = pool.GetTcpBufferLimit();

#if OT_TEST_FIXED_MESSAGE_POOL
    {
        uint16_t initialFree = pool.GetFreeBufferCount();
        uint16_t total       = pool.GetTotalBufferCount();
        uint16_t percentLimit =
            static_cast<uint16_t>((static_cast<uint32_t>(total) * MessagePool::kTcpMaxBufferPercent) / 100);
        uint16_t     reservedLimit = static_cast<uint16_t>(total - Min(total, MessagePool::kTcpMinReservedBuffers));
        MessageQueue heldTcp;
        MessageQueue heldOther;
        Message     *released;

        VerifyOrQuit(limit == Min(percentLimit, reservedLimit));
        VerifyOrQuit(limit > 0);
        VerifyOrQuit(pool.GetAvailableTcpBufferCount() == limit);

        for (uint16_t i = 0; i < limit; i++)
        {
            OwnedPtr<Message> msg;

            SuccessOrQuit(pool.Allocate(Message::kTypeTcp, msg));
            heldTcp.Enqueue(*msg.Release());
        }

        VerifyOrQuit(pool.GetTcpBufferCount() == limit);
        VerifyOrQuit(pool.GetAvailableTcpBufferCount() == 0);

        {
            OwnedPtr<Message> denied;

            VerifyOrQuit(pool.Allocate(Message::kTypeTcp, denied) == kErrorNoBufs);
            VerifyOrQuit(denied == nullptr);
        }

        heldTcp.DequeueAndFreeAll();
        VerifyOrQuit(pool.GetTcpBufferCount() == 0);
        VerifyOrQuit(pool.GetAvailableTcpBufferCount() == limit);

        DrainPoolToFreeCount(*instance, heldOther, MessagePool::kTcpMinReservedBuffers);
        VerifyOrQuit(pool.GetFreeBufferCount() == MessagePool::kTcpMinReservedBuffers);
        VerifyOrQuit(pool.GetAvailableTcpBufferCount() == 0);

        {
            OwnedPtr<Message> denied;

            VerifyOrQuit(pool.Allocate(Message::kTypeTcp, denied) == kErrorNoBufs);
            VerifyOrQuit(pool.GetFreeBufferCount() == MessagePool::kTcpMinReservedBuffers);
        }

        released = heldOther.GetHead();
        VerifyOrQuit(released != nullptr);
        heldOther.DequeueAndFree(*released);
        VerifyOrQuit(pool.GetFreeBufferCount() == MessagePool::kTcpMinReservedBuffers + 1);
        VerifyOrQuit(pool.GetAvailableTcpBufferCount() == 1);

        {
            OwnedPtr<Message> single;

            SuccessOrQuit(pool.Allocate(Message::kTypeTcp, single));
            VerifyOrQuit(pool.GetTcpBufferCount() == 1);
            VerifyOrQuit(pool.GetAvailableTcpBufferCount() == 0);
            single.Free();
            VerifyOrQuit(pool.GetTcpBufferCount() == 0);
        }

        heldOther.DequeueAndFreeAll();
        VerifyOrQuit(pool.GetFreeBufferCount() == initialFree);
    }
#elif OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE
    VerifyOrQuit(limit == NumericLimits<uint16_t>::kMax);
    VerifyOrQuit(pool.GetAvailableTcpBufferCount() == NumericLimits<uint16_t>::kMax);
    {
        OwnedPtr<Message> msg;

        SuccessOrQuit(pool.Allocate(Message::kTypeTcp, msg));
        VerifyOrQuit(pool.GetTcpBufferCount() == 1);
        msg.Free();
        VerifyOrQuit(pool.GetTcpBufferCount() == 0);
    }
#else
    OT_UNUSED_VARIABLE(limit);
#endif // OT_TEST_FIXED_MESSAGE_POOL

    testFreeInstance(instance);
}

static void TestSendBufferBasicAndQuota(void)
{
    static constexpr uint16_t kChunkLen = 180;
    static constexpr uint16_t kTotalLen = kChunkLen * 4;

    Instance          *instance = testInitInstance();
    MessagePool       &pool     = instance->Get<MessagePool>();
    Ip6::TcpSendBuffer sendBuf;
    uint8_t            txData[kTotalLen];
    uint8_t            readData[kTotalLen];
    uint16_t           written = 0;
#if OT_TEST_FIXED_MESSAGE_POOL
    uint16_t initialFree = pool.GetFreeBufferCount();
#endif

    printf("TestSendBufferBasicAndQuota\n");

    FillPattern(txData, sizeof(txData), 0x17);

    // Uninitialized buffer (mMaxBytes == 0) rejects writes and preserves message ownership.
    {
        OwnedPtr<Message> msg;

        VerifyOrQuit(sendBuf.AppendMessage(msg) == kErrorInvalidArgs);
        SuccessOrQuit(pool.Allocate(Message::kTypeTcp, msg));
        SuccessOrQuit(msg->AppendBytes(txData, 10));
        VerifyOrQuit(sendBuf.AppendMessage(msg) == kErrorNoBufs);
        VerifyOrQuit(msg != nullptr);
        msg.Free();

        VerifyOrQuit(sendBuf.AppendBytes(*instance, txData, 10, written) == kErrorNoBufs);
        VerifyOrQuit(written == 0);
        VerifyOrQuit(pool.GetTcpBufferCount() == 0);
    }

    sendBuf.Init(800);
    VerifyOrQuit(sendBuf.IsEmpty());
    VerifyOrQuit(sendBuf.GetMaxBytes() == 800);
    VerifyOrQuit(sendBuf.GetQueuedBytes() == 0);
    VerifyOrQuit(sendBuf.GetFreeBytes() == 800);
    VerifyOrQuit(sendBuf.GetBufferCount() == 0);

    {
        OwnedPtr<Message> emptyMsg;

        VerifyOrQuit(sendBuf.AppendMessage(emptyMsg) == kErrorInvalidArgs);
        VerifyOrQuit(sendBuf.AppendBytes(*instance, nullptr, 10, written) == kErrorInvalidArgs);
        SuccessOrQuit(sendBuf.AppendBytes(*instance, nullptr, 0, written));
        VerifyOrQuit(written == 0);

        SuccessOrQuit(pool.Allocate(Message::kTypeTcp, emptyMsg));
        SuccessOrQuit(sendBuf.AppendMessage(emptyMsg));
        VerifyOrQuit(emptyMsg == nullptr);
        VerifyOrQuit(sendBuf.IsEmpty());
        VerifyOrQuit(sendBuf.GetBufferCount() == 0);
        VerifyOrQuit(pool.GetTcpBufferCount() == 0);
    }

    // Zero-copy adoption of `kTypeTcp` message, oversize rejection, and non-empty message append.
    {
        OwnedPtr<Message> msg1;
        OwnedPtr<Message> msgTooLarge;
        OwnedPtr<Message> msg2;
        uint16_t          msg1Bufs;

        SuccessOrQuit(pool.Allocate(Message::kTypeTcp, msg1));
        SuccessOrQuit(msg1->AppendBytes(txData, kChunkLen));
        msg1Bufs = msg1->GetBufferCount();

        SuccessOrQuit(sendBuf.AppendMessage(msg1));
        VerifyOrQuit(msg1 == nullptr);
        VerifyOrQuit(sendBuf.GetQueuedBytes() == kChunkLen);
        VerifyOrQuit(sendBuf.GetBufferCount() == msg1Bufs);
        VerifyOrQuit(pool.GetTcpBufferCount() == msg1Bufs);

        SuccessOrQuit(pool.Allocate(Message::kTypeTcp, msgTooLarge));
        SuccessOrQuit(msgTooLarge->AppendBytes(txData, 700));
        VerifyOrQuit(sendBuf.AppendMessage(msgTooLarge) == kErrorNoBufs);
        VerifyOrQuit(msgTooLarge != nullptr);
        VerifyOrQuit(msgTooLarge->GetLength() == 700);
        msgTooLarge.Free();

        SuccessOrQuit(pool.Allocate(Message::kTypeOther, msg2));
        SuccessOrQuit(msg2->AppendBytes(txData + kChunkLen, kChunkLen));
        SuccessOrQuit(sendBuf.AppendMessage(msg2));
        VerifyOrQuit(msg2 == nullptr);
        VerifyOrQuit(sendBuf.GetQueuedBytes() == kChunkLen * 2);
        VerifyOrQuit(sendBuf.GetBufferCount() == pool.GetTcpBufferCount());
    }

    {
        SuccessOrQuit(sendBuf.AppendBytes(*instance, txData + kChunkLen * 2, kChunkLen, written));
        VerifyOrQuit(written == kChunkLen);
        SuccessOrQuit(sendBuf.AppendBytes(*instance, txData + kChunkLen * 3, kChunkLen, written));
        VerifyOrQuit(written == kChunkLen);

        VerifyOrQuit(sendBuf.GetQueuedBytes() == kTotalLen);
        VerifyOrQuit(sendBuf.GetFreeBytes() == 800 - kTotalLen);
        VerifyOrQuit(sendBuf.GetBufferCount() == pool.GetTcpBufferCount());
    }

    {
        OwnedPtr<Message> dest;

        SuccessOrQuit(sendBuf.Read(0, readData, kTotalLen));
        VerifyOrQuit(memcmp(readData, txData, kTotalLen) == 0);

        SuccessOrQuit(sendBuf.Read(123, readData, 311));
        VerifyOrQuit(memcmp(readData, txData + 123, 311) == 0);

        VerifyOrQuit(sendBuf.Read(kTotalLen, readData, 1) == kErrorInvalidArgs);
        VerifyOrQuit(sendBuf.Read(kTotalLen + 1, readData, 0) == kErrorInvalidArgs);
        VerifyOrQuit(sendBuf.Read(0, nullptr, 1) == kErrorInvalidArgs);
        SuccessOrQuit(sendBuf.Read(kTotalLen, nullptr, 0));

        SuccessOrQuit(pool.Allocate(Message::kTypeOther, dest));
        SuccessOrQuit(dest->AppendBytes("HDR", 3));
        SuccessOrQuit(sendBuf.CopyTo(77, 450, *dest));
        VerifyOrQuit(dest->GetLength() == 453);
        SuccessOrQuit(dest->Read(3, readData, 450));
        VerifyOrQuit(memcmp(readData, txData + 77, 450) == 0);
        VerifyOrQuit(sendBuf.CopyTo(kTotalLen, 1, *dest) == kErrorInvalidArgs);
        VerifyOrQuit(dest->GetLength() == 453);
        dest.Free();
    }

    {
        uint16_t offset = 0;

        while (!sendBuf.IsEmpty())
        {
            uint16_t step     = Min<uint16_t>(55, sendBuf.GetQueuedBytes());
            uint16_t prevBufs = sendBuf.GetBufferCount();

            sendBuf.AdvanceUna(step);
            offset = static_cast<uint16_t>(offset + step);

            VerifyOrQuit(sendBuf.GetQueuedBytes() == kTotalLen - offset);
            VerifyOrQuit(sendBuf.GetBufferCount() <= prevBufs);
            VerifyOrQuit(sendBuf.GetBufferCount() == pool.GetTcpBufferCount());

            if (!sendBuf.IsEmpty())
            {
                SuccessOrQuit(sendBuf.Read(0, readData, sendBuf.GetQueuedBytes()));
                VerifyOrQuit(memcmp(readData, txData + offset, sendBuf.GetQueuedBytes()) == 0);
            }
        }

        VerifyOrQuit(sendBuf.GetBufferCount() == 0);
        VerifyOrQuit(pool.GetTcpBufferCount() == 0);
    }

    {
        sendBuf.Init(250);
        SuccessOrQuit(sendBuf.AppendBytes(*instance, txData, 400, written));
        VerifyOrQuit(written == 250);
        VerifyOrQuit(sendBuf.AppendBytes(*instance, txData, 10, written) == kErrorNoBufs);
        VerifyOrQuit(written == 0);
        sendBuf.AdvanceUna(1000);
        VerifyOrQuit(sendBuf.IsEmpty());
        VerifyOrQuit(pool.GetTcpBufferCount() == 0);
    }

#if OT_TEST_FIXED_MESSAGE_POOL
    {
        MessageQueue heldQueue;

        // Single available TCP buffer fills head buffer completely without crossing reserved floor.
        sendBuf.Init(4096);
        DrainPoolToFreeCount(*instance, heldQueue, MessagePool::kTcpMinReservedBuffers + 1);

        SuccessOrQuit(sendBuf.AppendBytes(*instance, txData, kTotalLen, written));
        VerifyOrQuit(written > 0);
        VerifyOrQuit(written < kBufferDataSize);
        VerifyOrQuit(sendBuf.GetBufferCount() == 1);
        VerifyOrQuit(pool.GetTcpBufferCount() == 1);
        VerifyOrQuit(pool.GetFreeBufferCount() == MessagePool::kTcpMinReservedBuffers);
        SuccessOrQuit(sendBuf.Read(0, readData, written));
        VerifyOrQuit(memcmp(readData, txData, written) == 0);
        VerifyOrQuit(sendBuf.AppendBytes(*instance, txData, 10, written) == kErrorNoBufs);
        VerifyOrQuit(written == 0);

        sendBuf.Free();
        heldQueue.DequeueAndFreeAll();

        // Two available TCP buffers pack completely; non-TCP AppendMessage is blocked and preserved untouched.
        sendBuf.Init(4096);
        DrainPoolToFreeCount(*instance, heldQueue, MessagePool::kTcpMinReservedBuffers + 2);

        SuccessOrQuit(sendBuf.AppendBytes(*instance, txData, kTotalLen, written));
        VerifyOrQuit(written > 0);
        VerifyOrQuit(written < kTotalLen);
        VerifyOrQuit(sendBuf.GetBufferCount() == 2);
        VerifyOrQuit(pool.GetTcpBufferCount() == 2);
        VerifyOrQuit(pool.GetFreeBufferCount() == MessagePool::kTcpMinReservedBuffers);

        VerifyOrQuit(sendBuf.AppendBytes(*instance, txData, 100, written) == kErrorNoBufs);
        VerifyOrQuit(written == 0);
        VerifyOrQuit(pool.GetFreeBufferCount() == MessagePool::kTcpMinReservedBuffers);

        {
            OwnedPtr<Message> quotaBlockedMsg;

            SuccessOrQuit(pool.Allocate(Message::kTypeOther, quotaBlockedMsg));
            SuccessOrQuit(quotaBlockedMsg->AppendBytes(txData, 32));
            VerifyOrQuit(sendBuf.AppendMessage(quotaBlockedMsg) == kErrorNoBufs);
            VerifyOrQuit(quotaBlockedMsg != nullptr);
            VerifyOrQuit(quotaBlockedMsg->GetLength() == 32);
            quotaBlockedMsg.Free();
        }

        // Verify `AppendBytes` uses remaining free tail space even when `GetAvailableTcpBufferCount() == 0`.
        sendBuf.Free();
        heldQueue.DequeueAndFreeAll();

        sendBuf.Init(4096);
        SuccessOrQuit(sendBuf.AppendBytes(*instance, txData, 10, written));
        VerifyOrQuit(written == 10);
        VerifyOrQuit(sendBuf.GetBufferCount() == 1);

        DrainPoolToFreeCount(*instance, heldQueue, MessagePool::kTcpMinReservedBuffers);
        VerifyOrQuit(pool.GetAvailableTcpBufferCount() == 0);
        SuccessOrQuit(sendBuf.AppendBytes(*instance, txData + 10, kTotalLen - 10, written));
        VerifyOrQuit(written > 0);
        VerifyOrQuit(sendBuf.GetBufferCount() == 1);
        VerifyOrQuit(pool.GetFreeBufferCount() == MessagePool::kTcpMinReservedBuffers);
        SuccessOrQuit(sendBuf.Read(0, readData, sendBuf.GetQueuedBytes()));
        VerifyOrQuit(memcmp(readData, txData, sendBuf.GetQueuedBytes()) == 0);

        // Verify non-empty `AppendMessage` partial-allocation rollback preserves both buffers and `aMessage`.
        {
            OwnedPtr<Message> twoBufMsg;
            uint16_t          queuedBefore;
            uint16_t          tcpBufsBefore;

            SuccessOrQuit(pool.Allocate(Message::kTypeOther, twoBufMsg));
            SuccessOrQuit(twoBufMsg->AppendBytes(txData, static_cast<uint16_t>(kBufferDataSize + 32)));
            VerifyOrQuit(twoBufMsg->GetBufferCount() >= 2);

            sendBuf.Free();
            heldQueue.DequeueAndFreeAll();

            sendBuf.Init(4096);
            DrainPoolToFreeCount(*instance, heldQueue, MessagePool::kTcpMinReservedBuffers + 1);
            SuccessOrQuit(sendBuf.AppendBytes(*instance, txData, kTotalLen, written));
            VerifyOrQuit(sendBuf.GetBufferCount() == 1);

            heldQueue.DequeueAndFree(*heldQueue.GetHead());
            VerifyOrQuit(pool.GetAvailableTcpBufferCount() == 1);

            queuedBefore  = sendBuf.GetQueuedBytes();
            tcpBufsBefore = pool.GetTcpBufferCount();

            VerifyOrQuit(sendBuf.AppendMessage(twoBufMsg) == kErrorNoBufs);
            VerifyOrQuit(twoBufMsg != nullptr);
            VerifyOrQuit(twoBufMsg->GetLength() == static_cast<uint16_t>(kBufferDataSize + 32));
            VerifyOrQuit(sendBuf.GetQueuedBytes() == queuedBefore);
            VerifyOrQuit(sendBuf.GetBufferCount() == 1);
            VerifyOrQuit(pool.GetTcpBufferCount() == tcpBufsBefore);
            VerifyOrQuit(pool.GetFreeBufferCount() == MessagePool::kTcpMinReservedBuffers + 1);
            twoBufMsg.Free();
        }

        // Verify `CopyTo` rolls back `dest` cleanly on `kErrorNoBufs`.
        {
            OwnedPtr<Message> dest;

            SuccessOrQuit(pool.Allocate(Message::kTypeOther, dest));
            SuccessOrQuit(dest->AppendBytes("HDR", 3));
            DrainPoolToFreeCount(*instance, heldQueue, 0);
            VerifyOrQuit(sendBuf.CopyTo(0, sendBuf.GetQueuedBytes(), *dest) == kErrorNoBufs);
            VerifyOrQuit(dest->GetLength() == 3);
            dest.Free();
        }

        sendBuf.Free();
        heldQueue.DequeueAndFreeAll();
        VerifyOrQuit(pool.GetTcpBufferCount() == 0);
        VerifyOrQuit(pool.GetFreeBufferCount() == initialFree);
    }
#else
    sendBuf.Free();
    VerifyOrQuit(pool.GetTcpBufferCount() == 0);
#endif // OT_TEST_FIXED_MESSAGE_POOL

    // Verify adopting a `kTypeTcp` message with non-zero reserved header and a non-TCP message on empty buffer.
    {
        OwnedPtr<Message> reservedTail;
        OwnedPtr<Message> otherMsg;

        sendBuf.Init(1024);
        SuccessOrQuit(pool.Allocate(Message::kTypeTcp, reservedTail));
        SuccessOrQuit(reservedTail->AppendBytes(txData, 64));
        reservedTail->RemoveHeader(60);
        VerifyOrQuit(reservedTail->GetLength() == 4);

        SuccessOrQuit(sendBuf.AppendMessage(reservedTail));
        VerifyOrQuit(reservedTail == nullptr);
        SuccessOrQuit(sendBuf.AppendBytes(*instance, txData + 64, 128, written));
        VerifyOrQuit(written == 128);
        SuccessOrQuit(sendBuf.Read(0, readData, 132));
        VerifyOrQuit(memcmp(readData, txData + 60, 132) == 0);
        sendBuf.Free();
        VerifyOrQuit(pool.GetTcpBufferCount() == 0);

        sendBuf.Init(1024);
        SuccessOrQuit(pool.Allocate(Message::kTypeOther, otherMsg));
        SuccessOrQuit(otherMsg->AppendBytes(txData, 80));
        SuccessOrQuit(sendBuf.AppendMessage(otherMsg));
        VerifyOrQuit(otherMsg == nullptr);
        VerifyOrQuit(sendBuf.GetQueuedBytes() == 80);
        VerifyOrQuit(sendBuf.GetBufferCount() == pool.GetTcpBufferCount());
        SuccessOrQuit(sendBuf.Read(0, readData, 80));
        VerifyOrQuit(memcmp(readData, txData, 80) == 0);
        sendBuf.Free();
        VerifyOrQuit(pool.GetTcpBufferCount() == 0);

        // Verify a `kTypeTcp` message with `mReserved >= kBufferDataSize` is copied rather than adopted directly.
        {
            OwnedPtr<Message> largeReserveMsg;

            sendBuf.Init(1024);
            SuccessOrQuit(pool.Allocate(Message::kTypeTcp, kBufferDataSize + 16, largeReserveMsg));
            SuccessOrQuit(largeReserveMsg->AppendBytes(txData, 16));
            VerifyOrQuit(largeReserveMsg->GetBufferCount() >= 2);

            SuccessOrQuit(sendBuf.AppendMessage(largeReserveMsg));
            VerifyOrQuit(largeReserveMsg == nullptr);
            VerifyOrQuit(sendBuf.GetQueuedBytes() == 16);
            VerifyOrQuit(sendBuf.GetBufferCount() == 1);
            VerifyOrQuit(pool.GetTcpBufferCount() == 1);
            SuccessOrQuit(sendBuf.Read(0, readData, 16));
            VerifyOrQuit(memcmp(readData, txData, 16) == 0);
            sendBuf.Free();
            VerifyOrQuit(pool.GetTcpBufferCount() == 0);
        }
    }

    testFreeInstance(instance);
}

#endif // OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE

} // namespace ot

int main(void)
{
#if OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
    ot::TestMessagePoolTcpQuota();
    ot::TestSendBufferBasicAndQuota();
#endif

    printf("All tests passed\n");
    return 0;
}
