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
 *   This file includes definitions for framing Spinel frames on a byte stream (the network RCP QUIC stream).
 *
 *   Each frame is `length (u16, big-endian) | frame`, with a length of 1 to `kMaxFrameLength` bytes.
 */

#ifndef OT_POSIX_PLATFORM_NET_RCP_FRAMING_HPP_
#define OT_POSIX_PLATFORM_NET_RCP_FRAMING_HPP_

#include <stdint.h>

#include <openthread/error.h>

namespace ot {
namespace Posix {
namespace NetRcp {

static constexpr uint16_t kMaxFrameLength  = 1500; ///< Largest Spinel frame a network RCP transport carries.
static constexpr uint8_t  kLengthFieldSize = 2;    ///< Size of the stream length prefix.

/**
 * Writes the length prefix of a frame.
 *
 * @param[in]  aLength  The frame length.
 * @param[out] aPrefix  The prefix, `kLengthFieldSize` bytes.
 *
 * @retval OT_ERROR_NONE          The prefix was written.
 * @retval OT_ERROR_INVALID_ARGS  @p aLength is 0 or more than `kMaxFrameLength`.
 */
otError EncodeFramePrefix(uint16_t aLength, uint8_t *aPrefix);

/**
 * Reassembles length-prefixed frames from a byte stream.
 */
class FrameReassembler
{
public:
    /**
     * Is called for every whole frame.
     *
     * @param[in] aContext  The context passed to `Feed()`.
     * @param[in] aFrame    The frame; valid only during the call.
     * @param[in] aLength   The frame length.
     */
    typedef void (*FrameHandler)(void *aContext, const uint8_t *aFrame, uint16_t aLength);

    /**
     * Initializes an empty reassembler.
     */
    FrameReassembler(void) { Reset(); }

    /**
     * Discards any partial frame.
     */
    void Reset(void) { mFill = 0; }

    /**
     * Feeds stream bytes.
     *
     * @param[in] aData     The bytes.
     * @param[in] aLength   The number of bytes.
     * @param[in] aHandler  Called for every whole frame, in order.
     * @param[in] aContext  Passed to @p aHandler.
     *
     * @retval OT_ERROR_NONE   All bytes were consumed.
     * @retval OT_ERROR_PARSE  A length prefix was 0 or more than `kMaxFrameLength`; the stream must be closed.
     */
    otError Feed(const uint8_t *aData, size_t aLength, FrameHandler aHandler, void *aContext);

    /**
     * Indicates whether a frame is partly received.
     *
     * @retval TRUE   Some bytes of a frame are buffered.
     * @retval FALSE  The stream is at a frame boundary.
     */
    bool IsMidFrame(void) const { return mFill != 0; }

private:
    uint16_t mFill;
    uint8_t  mBuffer[kLengthFieldSize + kMaxFrameLength];
};

} // namespace NetRcp
} // namespace Posix
} // namespace ot

#endif // OT_POSIX_PLATFORM_NET_RCP_FRAMING_HPP_
