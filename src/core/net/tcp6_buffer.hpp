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
 *   This file includes definitions for `MessagePool`-native TCP transmit stream
 *   buffering.
 */

#ifndef OT_CORE_NET_TCP6_BUFFER_HPP_
#define OT_CORE_NET_TCP6_BUFFER_HPP_

#include "openthread-core-config.h"

#if OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE

#include <stdint.h>

#include "common/error.hpp"
#include "common/message.hpp"
#include "common/non_copyable.hpp"
#include "common/num_utils.hpp"
#include "common/numeric_limits.hpp"
#include "common/owned_ptr.hpp"

namespace ot {
namespace Ip6 {

/**
 * @addtogroup core-tcp
 *
 * @{
 */

/**
 * Implements a `Message`-backed TCP transmit stream buffer with per-connection byte limits and `MessagePool` TCP quota
 * enforcement via `Message::kTypeTcp`.
 */
class TcpSendBuffer : private NonCopyable
{
public:
    static constexpr uint16_t kMaxCapacity = NumericLimits<uint16_t>::kMax - Message::kBufferDataSize;

    /**
     * Initializes an empty `TcpSendBuffer` with zero byte capacity.
     */
    TcpSendBuffer(void)
        : mMaxBytes(0)
    {
    }

    /**
     * Destroys the `TcpSendBuffer`, freeing any remaining queued message.
     */
    ~TcpSendBuffer(void) = default;

    /**
     * Initializes (or re-initializes) the send buffer.
     *
     * Any previously queued bytes are freed before applying @p aMaxBytes (clamped to `kMaxCapacity`).
     *
     * @param[in] aMaxBytes  The maximum number of payload bytes allowed in this send buffer.
     */
    void Init(uint16_t aMaxBytes);

    /**
     * Frees the queued transmit message and resets capacity to zero.
     */
    void Free(void);

    /**
     * Appends an already-allocated `Message` to the end of the transmit stream.
     *
     * Enqueues all bytes `[0, aMessage->GetLength())`. When the send buffer is empty and @p aMessage is already a
     * `Message::kTypeTcp` message with reserved header size below `Message::kBufferDataSize`, ownership is adopted
     * zero-copy; otherwise bytes are copied into a `Message::kTypeTcp` backing message subject to `MessagePool` TCP
     * quota enforcement. On `kErrorNone`, @p aMessage is consumed (leaving @p aMessage null; an empty message is freed
     * immediately). On error, ownership of @p aMessage is preserved untouched in the caller.
     *
     * @param[in,out] aMessage  The `OwnedPtr` owning the message to append.
     *
     * @retval kErrorNone         Successfully appended @p aMessage.
     * @retval kErrorInvalidArgs  @p aMessage is null.
     * @retval kErrorNoBufs       Appending @p aMessage would exceed `mMaxBytes` or `MessagePool` TCP buffer quota.
     */
    Error AppendMessage(OwnedPtr<Message> &aMessage);

    /**
     * Appends raw bytes to the transmit stream, packing into the tail buffer when possible and stopping cleanly on
     * `mMaxBytes` or `MessagePool` TCP buffer quota limits.
     *
     * @param[in]  aInstance  The OpenThread instance.
     * @param[in]  aData      Pointer to the bytes to append (may be `nullptr` only when @p aLength is 0).
     * @param[in]  aLength    Number of bytes to append.
     * @param[out] aWritten   Number of bytes actually accepted into the send buffer (may be partial on tight pools).
     *
     * @retval kErrorNone         At least one byte was accepted (or @p aLength was 0).
     * @retval kErrorInvalidArgs  @p aLength is non-zero and @p aData is null.
     * @retval kErrorNoBufs       Zero bytes could be accepted due to `mMaxBytes`, TCP quota, or pool exhaustion.
     */
    Error AppendBytes(Instance &aInstance, const uint8_t *aData, uint16_t aLength, uint16_t &aWritten);

    /**
     * Reads an arbitrary byte range `[aOffset, aOffset + aLength)` from the queued transmit stream without mutating
     * the buffer.
     *
     * @param[in]  aOffset  Byte offset from the start of the unacknowledged transmit stream.
     * @param[out] aBuffer  Destination buffer (may be `nullptr` only when @p aLength is 0).
     * @param[in]  aLength  Number of bytes to read.
     *
     * @retval kErrorNone         Successfully read @p aLength bytes into @p aBuffer.
     * @retval kErrorInvalidArgs  The requested range exceeds queued bytes or @p aBuffer is null for non-zero length.
     */
    Error Read(uint16_t aOffset, uint8_t *aBuffer, uint16_t aLength) const;

    /**
     * Copies an arbitrary byte range `[aOffset, aOffset + aLength)` from the transmit stream onto the end of @p aDest
     * without mutating the send buffer.
     *
     * On `kErrorNoBufs`, @p aDest is rolled back to its original length.
     *
     * @param[in]     aOffset  Byte offset from the start of the unacknowledged transmit stream.
     * @param[in]     aLength  Number of bytes to copy.
     * @param[in,out] aDest    Destination `Message` to append the copied bytes to.
     *
     * @retval kErrorNone         Successfully copied @p aLength bytes to @p aDest.
     * @retval kErrorInvalidArgs  The requested range exceeds queued bytes.
     * @retval kErrorNoBufs       Insufficient buffers to grow @p aDest.
     */
    Error CopyTo(uint16_t aOffset, uint16_t aLength, Message &aDest) const;

    /**
     * Advances the send buffer head past @p aAckedBytes acknowledged bytes in O(1) amortized time, freeing the backing
     * message when fully acknowledged or reclaiming fully acknowledged leading buffers in place via
     * `Message::RemoveHeader()`.
     *
     * @param[in] aAckedBytes  Number of bytes acknowledged (clamped to `GetQueuedBytes()`).
     */
    void AdvanceUna(uint16_t aAckedBytes);

    /**
     * Returns the number of unacknowledged bytes currently queued.
     *
     * @returns The number of queued bytes.
     */
    uint16_t GetQueuedBytes(void) const { return (mMessage != nullptr) ? mMessage->GetLength() : 0; }

    /**
     * Returns the remaining per-connection byte capacity (`mMaxBytes - GetQueuedBytes()`).
     *
     * @returns The number of free bytes up to `mMaxBytes`.
     */
    uint16_t GetFreeBytes(void) const
    {
        uint16_t queued = GetQueuedBytes();

        return (mMaxBytes > queued) ? static_cast<uint16_t>(mMaxBytes - queued) : 0;
    }

    /**
     * Returns the configured per-connection maximum byte capacity.
     *
     * @returns The maximum byte capacity.
     */
    uint16_t GetMaxBytes(void) const { return mMaxBytes; }

    /**
     * Indicates whether the send buffer contains no queued bytes.
     *
     * @retval TRUE   The send buffer is empty.
     * @retval FALSE  The send buffer contains queued bytes.
     */
    bool IsEmpty(void) const { return (GetQueuedBytes() == 0); }

    /**
     * Returns the exact number of `MessagePool` buffers currently held by this send buffer.
     *
     * @returns The number of buffers currently held.
     */
    uint16_t GetBufferCount(void) const { return (mMessage != nullptr) ? mMessage->GetBufferCount() : 0; }

private:
    OwnedPtr<Message> mMessage;
    uint16_t          mMaxBytes;
};

/**
 * @}
 */

} // namespace Ip6
} // namespace ot

#endif // OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE

#endif // OT_CORE_NET_TCP6_BUFFER_HPP_
