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
 *   This file includes definitions for the network RCP retry shim: a small ARQ for Spinel frames over UDP.
 *
 *   Each direction has a `ShimSender` and a `ShimReceiver`. The sender keeps up to 64 frames (16 KiB) in flight,
 *   resends each one on a fixed timer (never backed off) until it is acknowledged, and gives it up after 2 s, when a
 *   Spinel answer would be useless. The receiver delivers frames in order, each once, buffers up to 8 out of order and
 *   acknowledges every DATA at once. Sequence numbers wrap at 2^32 and compare in serial-number order. A DATA with no
 *   frame is a keep-alive: sequenced and acknowledged like any other, never delivered.
 *
 *   Wire format (big-endian):
 *
 *       DATA = 0x01 | seq (u32) | base (u32) | frame (0..1500 bytes)
 *       ACK  = 0x02 | next (u32) | mask (u32)
 *
 *   `base` is the oldest `seq` the sender still holds; `next` is the next `seq` the receiver will deliver and bit `i`
 *   of `mask` says `next + 1 + i` is buffered. Both classes are pure: no sockets, the time is passed in microseconds.
 */

#ifndef OT_POSIX_PLATFORM_NET_RCP_SHIM_HPP_
#define OT_POSIX_PLATFORM_NET_RCP_SHIM_HPP_

#include <stdint.h>

#include <openthread/error.h>

#include "net_rcp_framing.hpp"

namespace ot {
namespace Posix {
namespace NetRcp {

static constexpr uint32_t kShimWindow         = 64;      ///< Frames in flight; also how far ahead `next` accepts.
static constexpr uint32_t kShimBudget         = 16384;   ///< Frame bytes the sender holds.
static constexpr uint8_t  kShimRxSlots        = 8;       ///< Out-of-order frames the receiver buffers.
static constexpr uint64_t kShimMaxAgeUs       = 2000000; ///< A frame unacked this long is given up.
static constexpr uint64_t kShimRetryDefaultUs = 5000;    ///< Default retry interval.
static constexpr uint8_t  kShimDataHeaderSize = 9;       ///< `kind`, `seq`, `base`.
static constexpr uint8_t  kShimAckSize        = 9;       ///< `kind`, `next`, `mask`.
static constexpr uint16_t kShimMaxDatagram    = kShimDataHeaderSize + kMaxFrameLength; ///< Largest shim datagram.
static constexpr uint64_t kNoDeadline         = UINT64_MAX;                            ///< No timer pending.

/**
 * Shim message kinds.
 */
enum ShimKind : uint8_t
{
    kShimData = 0x01, ///< DATA: one frame, or none for a keep-alive.
    kShimAck  = 0x02, ///< ACK.
};

/**
 * A decoded shim message, pointing into the datagram it was decoded from.
 */
struct ShimMessage
{
    uint8_t        mKind;        ///< A `ShimKind`.
    uint32_t       mSeq;         ///< DATA: the frame's sequence number.
    uint32_t       mBase;        ///< DATA: the oldest sequence number the sender still holds.
    const uint8_t *mFrame;       ///< DATA: the frame.
    uint16_t       mFrameLength; ///< DATA: the frame length, 0 for a keep-alive.
    uint32_t       mNext;        ///< ACK: the next sequence number the receiver will deliver.
    uint32_t       mMask;        ///< ACK: bit `i` set when `mNext + 1 + i` is buffered.
};

/**
 * Decodes a shim datagram.
 *
 * @param[in]  aDatagram  The datagram.
 * @param[in]  aLength    The datagram length.
 * @param[out] aMessage   The message.
 *
 * @retval OT_ERROR_NONE   The message was decoded.
 * @retval OT_ERROR_PARSE  Unknown kind, a DATA shorter than its header or with a frame over `kMaxFrameLength`, or an
 *                         ACK that is not `kShimAckSize` bytes.
 */
otError DecodeShim(const uint8_t *aDatagram, size_t aLength, ShimMessage &aMessage);

/**
 * Encodes an ACK.
 *
 * @param[in]  aNext    The next sequence number the receiver will deliver.
 * @param[in]  aMask    Bit `i` set when `aNext + 1 + i` is buffered.
 * @param[out] aBuffer  The output buffer, at least `kShimAckSize` bytes.
 *
 * @returns The number of bytes written.
 */
uint16_t EncodeShimAck(uint32_t aNext, uint32_t aMask, uint8_t *aBuffer);

/**
 * Encodes a DATA.
 *
 * @param[in]  aSeq     The frame's sequence number.
 * @param[in]  aBase    The oldest sequence number the sender still holds.
 * @param[in]  aFrame   The frame (may be `nullptr` when @p aLength is 0).
 * @param[in]  aLength  The frame length, at most `kMaxFrameLength`.
 * @param[out] aBuffer  The output buffer, at least `kShimDataHeaderSize + aLength` bytes.
 *
 * @returns The number of bytes written.
 */
uint16_t EncodeShimData(uint32_t aSeq, uint32_t aBase, const uint8_t *aFrame, uint16_t aLength, uint8_t *aBuffer);

/**
 * One direction's sender.
 */
class ShimSender
{
public:
    /**
     * Is called for every DATA datagram to send.
     *
     * @param[in] aContext   The context passed to `Process()`.
     * @param[in] aDatagram  The datagram; valid only during the call.
     * @param[in] aLength    The datagram length.
     */
    typedef void (*SendHandler)(void *aContext, const uint8_t *aDatagram, uint16_t aLength);

    /**
     * Initializes an empty sender with the default retry interval.
     */
    ShimSender(void) { Reset(kShimRetryDefaultUs); }

    /**
     * Discards every frame, restarts the sequence at 0 and clears the counters.
     *
     * @param[in] aRetryUs  The retry interval in microseconds.
     */
    void Reset(uint64_t aRetryUs);

    /**
     * Stores a frame, due at once.
     *
     * @param[in] aFrame   The frame (may be `nullptr` when @p aLength is 0, a keep-alive).
     * @param[in] aLength  The frame length, at most `kMaxFrameLength`.
     * @param[in] aNowUs   The current time in microseconds.
     *
     * @retval TRUE   The frame was stored.
     * @retval FALSE  The window or the byte budget is full, or the frame is too long; nothing was stored.
     */
    bool Push(const uint8_t *aFrame, uint16_t aLength, uint64_t aNowUs);

    /**
     * Handles an ACK: frees every held frame below @p aNext and every masked one.
     *
     * @param[in] aNext  The receiver's next sequence number.
     * @param[in] aMask  The receiver's mask.
     */
    void HandleAck(uint32_t aNext, uint32_t aMask);

    /**
     * Gives up frames past the age limit and sends every frame never sent or whose retry timer ran out.
     *
     * @param[in] aNowUs    The current time in microseconds.
     * @param[in] aHandler  Called for every DATA to send.
     * @param[in] aContext  Passed to @p aHandler.
     *
     * @returns The next deadline in microseconds, or `kNoDeadline` when nothing is held.
     */
    uint64_t Process(uint64_t aNowUs, SendHandler aHandler, void *aContext);

    /**
     * Returns the oldest sequence number still held, or the next one when nothing is held.
     *
     * @returns The base.
     */
    uint32_t GetBase(void) const { return (mCount > 0) ? mHeadSeq : mNextSeq; }

    /**
     * Returns the number of slots in use (acknowledged or expired frames behind a held one included).
     *
     * @returns The count.
     */
    uint32_t GetHeldCount(void) const { return mCount; }

    uint32_t mRetransmissions; ///< Frames sent again.
    uint32_t mExpired;         ///< Frames given up after `kShimMaxAgeUs`.
    uint32_t mAcked;           ///< Frames acknowledged.

private:
    struct Slot
    {
        bool     mHeld;
        bool     mSent;
        uint16_t mLength;
        uint64_t mFirstUs;
        uint64_t mLastUs;
        uint8_t  mFrame[kMaxFrameLength];
    };

    Slot &SlotFor(uint32_t aSeq) { return mSlots[aSeq % kShimWindow]; }
    void  Release(Slot &aSlot);
    void  AdvanceBase(void);

    uint64_t mRetryUs;
    uint32_t mNextSeq;
    uint32_t mHeadSeq;
    uint32_t mCount;
    uint32_t mUsedBytes;
    Slot     mSlots[kShimWindow];
};

/**
 * One direction's receiver.
 */
class ShimReceiver
{
public:
    /**
     * Is called for every frame delivered, in sequence order. Keep-alives are not delivered.
     *
     * @param[in] aContext  The context passed to `HandleData()`.
     * @param[in] aFrame    The frame; valid only during the call.
     * @param[in] aLength   The frame length.
     */
    typedef void (*DeliverHandler)(void *aContext, const uint8_t *aFrame, uint16_t aLength);

    /**
     * Initializes an empty receiver that expects sequence number 0.
     */
    ShimReceiver(void) { Reset(); }

    /**
     * Discards every buffered frame, expects sequence number 0 again and clears the counters.
     */
    void Reset(void);

    /**
     * Handles a DATA.
     *
     * @param[in]  aMessage   The DATA.
     * @param[in]  aHandler   Called for every frame now in order.
     * @param[in]  aContext   Passed to @p aHandler.
     * @param[out] aAckNext   The ACK's `next`.
     * @param[out] aAckMask   The ACK's `mask`.
     */
    void HandleData(const ShimMessage &aMessage,
                    DeliverHandler     aHandler,
                    void              *aContext,
                    uint32_t          &aAckNext,
                    uint32_t          &aAckMask);

    /**
     * Returns the next sequence number the receiver will deliver.
     *
     * @returns The next sequence number.
     */
    uint32_t GetNext(void) const { return mNext; }

    uint32_t mDuplicates; ///< Repeats of delivered or buffered frames.
    uint32_t mLost;       ///< Frames the sender gave up on that never arrived.
    uint32_t mOverflows;  ///< Frames neither buffered nor acknowledged (too far ahead or no free slot).

private:
    struct Slot
    {
        bool     mUsed;
        uint16_t mLength;
        uint32_t mSeq;
        uint8_t  mFrame[kMaxFrameLength];
    };

    Slot *FindSlot(uint32_t aSeq);
    Slot *FindFreeSlot(void);
    void  DeliverSlot(Slot &aSlot, DeliverHandler aHandler, void *aContext);
    void  Drain(DeliverHandler aHandler, void *aContext);
    void  SkipTo(uint32_t aBase, DeliverHandler aHandler, void *aContext);

    uint32_t mNext;
    Slot     mSlots[kShimRxSlots];
};

} // namespace NetRcp
} // namespace Posix
} // namespace ot

#endif // OT_POSIX_PLATFORM_NET_RCP_SHIM_HPP_
