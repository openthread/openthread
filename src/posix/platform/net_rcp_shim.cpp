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
 *   This file implements the network RCP retry shim.
 */

#include "openthread-posix-config.h"

#include "net_rcp_shim.hpp"

#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE

#include <string.h>

#include "common/code_utils.hpp"
#include "common/encoding.hpp"

namespace ot {
namespace Posix {
namespace NetRcp {

otError DecodeShim(const uint8_t *aDatagram, size_t aLength, ShimMessage &aMessage)
{
    otError error = OT_ERROR_PARSE;

    VerifyOrExit(aLength > 0);
    aMessage.mKind = aDatagram[0];

    switch (aMessage.mKind)
    {
    case kShimData:
        VerifyOrExit((aLength >= kShimDataHeaderSize) && (aLength - kShimDataHeaderSize <= kMaxFrameLength));
        aMessage.mSeq         = BigEndian::ReadUint32(&aDatagram[1]);
        aMessage.mBase        = BigEndian::ReadUint32(&aDatagram[5]);
        aMessage.mFrame       = &aDatagram[kShimDataHeaderSize];
        aMessage.mFrameLength = static_cast<uint16_t>(aLength - kShimDataHeaderSize);
        error                 = OT_ERROR_NONE;
        break;

    case kShimAck:
        VerifyOrExit(aLength == kShimAckSize);
        aMessage.mNext = BigEndian::ReadUint32(&aDatagram[1]);
        aMessage.mMask = BigEndian::ReadUint32(&aDatagram[5]);
        error          = OT_ERROR_NONE;
        break;

    default:
        break;
    }

exit:
    return error;
}

uint16_t EncodeShimAck(uint32_t aNext, uint32_t aMask, uint8_t *aBuffer)
{
    aBuffer[0] = kShimAck;
    BigEndian::WriteUint32(aNext, &aBuffer[1]);
    BigEndian::WriteUint32(aMask, &aBuffer[5]);

    return kShimAckSize;
}

uint16_t EncodeShimData(uint32_t aSeq, uint32_t aBase, const uint8_t *aFrame, uint16_t aLength, uint8_t *aBuffer)
{
    aBuffer[0] = kShimData;
    BigEndian::WriteUint32(aSeq, &aBuffer[1]);
    BigEndian::WriteUint32(aBase, &aBuffer[5]);

    if (aLength > 0)
    {
        memcpy(&aBuffer[kShimDataHeaderSize], aFrame, aLength);
    }

    return kShimDataHeaderSize + aLength;
}

//---------------------------------------------------------------------------------------------------------------------
// ShimSender

void ShimSender::Reset(uint64_t aRetryUs)
{
    mRetransmissions = 0;
    mExpired         = 0;
    mAcked           = 0;
    mRetryUs         = aRetryUs;
    mNextSeq         = 0;
    mHeadSeq         = 0;
    mCount           = 0;
    mUsedBytes       = 0;

    for (Slot &slot : mSlots)
    {
        slot.mHeld = false;
    }
}

bool ShimSender::Push(const uint8_t *aFrame, uint16_t aLength, uint64_t aNowUs)
{
    bool  pushed = false;
    Slot *slot;

    VerifyOrExit(aLength <= kMaxFrameLength);
    VerifyOrExit(mCount < kShimWindow);
    VerifyOrExit(mUsedBytes + aLength <= kShimBudget);

    if (mCount == 0)
    {
        mHeadSeq = mNextSeq;
    }

    slot           = &SlotFor(mNextSeq);
    slot->mHeld    = true;
    slot->mSent    = false;
    slot->mLength  = aLength;
    slot->mFirstUs = aNowUs;
    slot->mLastUs  = aNowUs;

    if (aLength > 0)
    {
        memcpy(slot->mFrame, aFrame, aLength);
    }

    mUsedBytes += aLength;
    mCount++;
    mNextSeq++;
    pushed = true;

exit:
    return pushed;
}

void ShimSender::Release(Slot &aSlot)
{
    aSlot.mHeld = false;
    mUsedBytes -= aSlot.mLength;
}

void ShimSender::AdvanceBase(void)
{
    while (mCount > 0 && !SlotFor(mHeadSeq).mHeld)
    {
        mHeadSeq++;
        mCount--;
    }
}

void ShimSender::HandleAck(uint32_t aNext, uint32_t aMask)
{
    for (uint32_t i = 0; i < mCount; i++)
    {
        uint32_t seq   = mHeadSeq + i;
        Slot    &slot  = SlotFor(seq);
        int32_t  delta = static_cast<int32_t>(seq - aNext);

        if (slot.mHeld && (delta < 0 || (delta >= 1 && delta <= 32 && ((aMask >> (delta - 1)) & 1) != 0)))
        {
            Release(slot);
            mAcked++;
        }
    }

    AdvanceBase();
}

uint64_t ShimSender::Process(uint64_t aNowUs, SendHandler aHandler, void *aContext)
{
    uint64_t deadline = kNoDeadline;
    uint32_t base;
    uint8_t  datagram[kShimMaxDatagram];

    for (uint32_t i = 0; i < mCount; i++)
    {
        Slot &slot = SlotFor(mHeadSeq + i);

        if (slot.mHeld && aNowUs - slot.mFirstUs >= kShimMaxAgeUs)
        {
            Release(slot);
            mExpired++;
        }
    }

    AdvanceBase();
    base = GetBase();

    for (uint32_t i = 0; i < mCount; i++)
    {
        uint32_t seq  = mHeadSeq + i;
        Slot    &slot = SlotFor(seq);
        uint64_t at;

        if (!slot.mHeld)
        {
            continue;
        }

        if (!slot.mSent || aNowUs - slot.mLastUs >= mRetryUs)
        {
            if (slot.mSent)
            {
                mRetransmissions++;
            }

            slot.mSent   = true;
            slot.mLastUs = aNowUs;
            aHandler(aContext, datagram, EncodeShimData(seq, base, slot.mFrame, slot.mLength, datagram));
        }

        at = slot.mLastUs + mRetryUs;

        if (at > slot.mFirstUs + kShimMaxAgeUs)
        {
            at = slot.mFirstUs + kShimMaxAgeUs;
        }

        if (at < deadline)
        {
            deadline = at;
        }
    }

    return deadline;
}

//---------------------------------------------------------------------------------------------------------------------
// ShimReceiver

void ShimReceiver::Reset(void)
{
    mNext       = 0;
    mDuplicates = 0;
    mLost       = 0;
    mOverflows  = 0;

    for (Slot &slot : mSlots)
    {
        slot.mUsed = false;
    }
}

ShimReceiver::Slot *ShimReceiver::FindSlot(uint32_t aSeq)
{
    Slot *found = nullptr;

    for (Slot &slot : mSlots)
    {
        if (slot.mUsed && slot.mSeq == aSeq)
        {
            found = &slot;
            break;
        }
    }

    return found;
}

ShimReceiver::Slot *ShimReceiver::FindFreeSlot(void)
{
    Slot *found = nullptr;

    for (Slot &slot : mSlots)
    {
        if (!slot.mUsed)
        {
            found = &slot;
            break;
        }
    }

    return found;
}

void ShimReceiver::DeliverSlot(Slot &aSlot, DeliverHandler aHandler, void *aContext)
{
    aSlot.mUsed = false;

    if (aSlot.mLength > 0)
    {
        aHandler(aContext, aSlot.mFrame, aSlot.mLength);
    }
}

void ShimReceiver::Drain(DeliverHandler aHandler, void *aContext)
{
    Slot *slot;

    while ((slot = FindSlot(mNext)) != nullptr)
    {
        mNext++;
        DeliverSlot(*slot, aHandler, aContext);
    }
}

void ShimReceiver::SkipTo(uint32_t aBase, DeliverHandler aHandler, void *aContext)
{
    uint32_t span      = aBase - mNext;
    uint32_t delivered = 0;

    // Deliver the buffered frames of the gap in sequence order: take the lowest one inside the gap until none is left.
    while (true)
    {
        Slot *lowest = nullptr;

        for (Slot &slot : mSlots)
        {
            if (slot.mUsed && (slot.mSeq - mNext) < span &&
                (lowest == nullptr || (slot.mSeq - mNext) < (lowest->mSeq - mNext)))
            {
                lowest = &slot;
            }
        }

        if (lowest == nullptr)
        {
            break;
        }

        delivered++;
        DeliverSlot(*lowest, aHandler, aContext);
    }

    mLost += span - delivered;
    mNext = aBase;
}

void ShimReceiver::HandleData(const ShimMessage &aMessage,
                              DeliverHandler     aHandler,
                              void              *aContext,
                              uint32_t          &aAckNext,
                              uint32_t          &aAckMask)
{
    int32_t delta;
    Slot   *slot;

    if (static_cast<int32_t>(mNext - aMessage.mBase) < 0)
    {
        // The sender gave up on everything below its base.
        SkipTo(aMessage.mBase, aHandler, aContext);
        Drain(aHandler, aContext);
    }

    delta = static_cast<int32_t>(aMessage.mSeq - mNext);

    if (delta < 0)
    {
        mDuplicates++;
    }
    else if (delta == 0)
    {
        mNext++;

        if (aMessage.mFrameLength > 0)
        {
            aHandler(aContext, aMessage.mFrame, aMessage.mFrameLength);
        }

        Drain(aHandler, aContext);
    }
    else if (static_cast<uint32_t>(delta) > kShimWindow)
    {
        mOverflows++;
    }
    else if (FindSlot(aMessage.mSeq) != nullptr)
    {
        mDuplicates++;
    }
    else if ((slot = FindFreeSlot()) == nullptr)
    {
        // Neither buffered nor acknowledged, so the sender sends it again.
        mOverflows++;
    }
    else
    {
        slot->mUsed   = true;
        slot->mSeq    = aMessage.mSeq;
        slot->mLength = aMessage.mFrameLength;
        memcpy(slot->mFrame, aMessage.mFrame, aMessage.mFrameLength);
    }

    aAckNext = mNext;
    aAckMask = 0;

    for (uint32_t i = 0; i < 32; i++)
    {
        if (FindSlot(mNext + 1 + i) != nullptr)
        {
            aAckMask |= (1u << i);
        }
    }
}

} // namespace NetRcp
} // namespace Posix
} // namespace ot

#endif // OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE
