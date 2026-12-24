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
 *   This file includes definitions for TCP option parsing, encoding, and MSS calculation.
 */

#ifndef OT_CORE_NET_TCP6_OPTIONS_HPP_
#define OT_CORE_NET_TCP6_OPTIONS_HPP_

#include "openthread-core-config.h"

#if OPENTHREAD_CONFIG_TCP_ENABLE

#include <stdint.h>

#include "common/clearable.hpp"
#include "common/error.hpp"
#include "common/message.hpp"
#include "net/ip6_headers.hpp"

namespace ot {
namespace Ip6 {

/**
 * @addtogroup core-tcp
 *
 * @{
 */

/**
 * Represents parsed or to-be-encoded TCP header options (RFC 9293, RFC 2018, RFC 7323, RFC 7413).
 */
struct TcpOptions : public Clearable<TcpOptions>
{
    /**
     * TCP option kinds.
     */
    enum OptionKind : uint8_t
    {
        kOptionEol           = 0,  ///< End of Option List (RFC 9293).
        kOptionNop           = 1,  ///< No-Operation (RFC 9293).
        kOptionMss           = 2,  ///< Maximum Segment Size (RFC 9293).
        kOptionWindowScale   = 3,  ///< Window Scale (RFC 7323).
        kOptionSackPermitted = 4,  ///< SACK-Permitted (RFC 2018).
        kOptionSack          = 5,  ///< Selective Acknowledgment (RFC 2018).
        kOptionTimestamps    = 8,  ///< Timestamps (RFC 7323).
        kOptionFastOpen      = 34, ///< TCP Fast Open Cookie (RFC 7413).
    };

    static constexpr uint8_t  kMaxSackBlocks           = 4;    ///< Max SACK blocks in a 40-byte TCP option area.
    static constexpr uint8_t  kMaxWindowScale          = 14;   ///< Max Window Scale shift count (RFC 7323 Sec. 2.3).
    static constexpr uint16_t kMinMss                  = 64;   ///< Min MSS floor before subtracting TCP options.
    static constexpr uint16_t kDefaultIp6Mss           = 1220; ///< Default IPv6 TCP MSS (1280 - 40 - 20, RFC 6691).
    static constexpr uint16_t kThreadDefaultMss        = 474;  ///< Default Thread TCP MSS.
    static constexpr uint8_t  kMinFastOpenCookieLength = 4;    ///< Min non-empty TFO cookie len (RFC 7413 Sec. 4.1.1).
    static constexpr uint8_t  kMaxFastOpenCookieLength = 16;   ///< Max TFO cookie length (RFC 7413 Sec. 4.1.1).

    /**
     * Represents a single TCP Selective Acknowledgment (SACK) block (RFC 2018).
     */
    struct SackBlock
    {
        uint32_t mLeftEdge;  ///< First sequence number of the block.
        uint32_t mRightEdge; ///< Sequence number immediately following the last byte of the block.

        /**
         * Overloads operator `==` to compare two `SackBlock` instances.
         *
         * @param[in]  aOther  The other `SackBlock` to compare with.
         *
         * @retval TRUE   If the two `SackBlock` instances are equal.
         * @retval FALSE  If the two `SackBlock` instances are not equal.
         */
        bool operator==(const SackBlock &aOther) const
        {
            return (mLeftEdge == aOther.mLeftEdge) && (mRightEdge == aOther.mRightEdge);
        }

        /**
         * Overloads operator `!=` to compare two `SackBlock` instances.
         *
         * @param[in]  aOther  The other `SackBlock` to compare with.
         *
         * @retval TRUE   If the two `SackBlock` instances are not equal.
         * @retval FALSE  If the two `SackBlock` instances are equal.
         */
        bool operator!=(const SackBlock &aOther) const { return !(*this == aOther); }
    };

    /**
     * Parses TCP options from a raw byte buffer.
     *
     * Clears `*this` before parsing. Stops immediately on `kOptionEol`, skips `kOptionNop` and well-formed unknown
     * options, clamps Window Scale shift counts to `kMaxWindowScale`, and retains up to `kMaxSackBlocks` SACK blocks.
     * On any structural error (`optLen < 2`, truncated option, or invalid fixed/RFC length for a known option), clears
     * `*this` and returns `kErrorParse`.
     *
     * @param[in]  aBytes   Pointer to the raw TCP options bytes (may be `nullptr` if @p aLength is zero).
     * @param[in]  aLength  Number of bytes in @p aBytes.
     *
     * @retval kErrorNone   Successfully parsed the TCP options.
     * @retval kErrorParse  Malformed TCP options.
     */
    Error Parse(const uint8_t *aBytes, uint16_t aLength);

    /**
     * Parses TCP options from a `Message`.
     *
     * Enforces @p aLength `<= TcpHeader::kMaxOptionsLength` before reading from @p aMessage at @p aOffset. Clears
     * `*this` before parsing and on any parse error.
     *
     * @param[in]  aMessage  The message containing the TCP options.
     * @param[in]  aOffset   Byte offset within @p aMessage where the TCP options begin.
     * @param[in]  aLength   Length of the TCP options in bytes.
     *
     * @retval kErrorNone   Successfully parsed the TCP options.
     * @retval kErrorParse  @p aLength exceeds `TcpHeader::kMaxOptionsLength`, @p aMessage is too short, or options are
     *                      malformed.
     */
    Error ParseFrom(const Message &aMessage, uint16_t aOffset, uint16_t aLength);

    /**
     * Returns the encoded wire length in bytes (including `NOP` alignment and 4-byte `EOL` padding).
     *
     * @returns The encoded TCP options length in bytes (always a multiple of 4).
     */
    uint16_t GetEncodedLength(void) const;

    /**
     * Encodes the configured TCP options into a raw byte buffer.
     *
     * Inserts `NOP` padding so 32-bit fields in Timestamps and SACK options are 4-byte aligned, clamps Window Scale
     * shift counts to `kMaxWindowScale`, and zero-pads the tail with `kOptionEol` to a 4-byte boundary.
     *
     * @param[out] aBuffer         Pointer to the output buffer (may be `nullptr` only if encoded length is zero).
     * @param[in]  aMaxLength      Capacity of @p aBuffer in bytes.
     * @param[out] aEncodedLength  Reference to receive the number of bytes written (zero on error).
     *
     * @retval kErrorNone         Successfully encoded the TCP options.
     * @retval kErrorNoBufs       Encoded length exceeds `Min(aMaxLength, TcpHeader::kMaxOptionsLength)`.
     * @retval kErrorInvalidArgs  Invalid option field values (e.g., `mSackBlockCount > kMaxSackBlocks`, invalid TFO
     *                            cookie length, or `aBuffer == nullptr` when non-empty).
     */
    Error Encode(uint8_t *aBuffer, uint16_t aMaxLength, uint16_t &aEncodedLength) const;

    /**
     * Encodes the configured TCP options and appends them to a `Message`.
     *
     * @param[in,out] aMessage  The message to append the encoded TCP options to.
     *
     * @retval kErrorNone         Successfully encoded and appended the TCP options.
     * @retval kErrorNoBufs       Encoded length exceeds `TcpHeader::kMaxOptionsLength` or insufficient message buffers.
     * @retval kErrorInvalidArgs  Invalid option field values.
     */
    Error EncodeTo(Message &aMessage) const;

    /**
     * Computes the effective send MSS per RFC 6691 without unsigned underflow.
     *
     * Computes `Min(Clamp(aPeerMss, kMinMss, Max(aMaxMss, kMinMss)), Max(aLocalMtu - 60, kMinMss)) - optionsLength`
     * with `optionsLength` clamped to `TcpHeader::kMaxOptionsLength`.
     *
     * @param[in]  aPeerMss        Peer-advertised MSS value (or default if peer omitted MSS option).
     * @param[in]  aLocalMtu       Local path/link IPv6 MTU in bytes.
     * @param[in]  aOptionsLength  TCP options length in bytes for outgoing data segments.
     * @param[in]  aMaxMss         Upper cap on MSS before subtracting @p aOptionsLength.
     *
     * @returns The effective TCP send MSS in bytes (always `>= kMinMss - TcpHeader::kMaxOptionsLength`).
     */
    static uint16_t ComputeEffectiveMss(uint16_t aPeerMss,
                                        uint16_t aLocalMtu,
                                        uint16_t aOptionsLength,
                                        uint16_t aMaxMss = kThreadDefaultMss);

    SackBlock mSackBlocks[kMaxSackBlocks];               ///< SACK blocks.
    uint32_t  mTsVal;                                    ///< Timestamp Value (TSval).
    uint32_t  mTsEcr;                                    ///< Timestamp Echo Reply (TSecr).
    uint16_t  mMss;                                      ///< Maximum Segment Size value.
    uint8_t   mWindowScale;                              ///< Window Scale shift count (clamped to `kMaxWindowScale`).
    uint8_t   mSackBlockCount;                           ///< Number of valid entries in `mSackBlocks`.
    uint8_t   mFastOpenCookie[kMaxFastOpenCookieLength]; ///< TCP Fast Open cookie bytes.
    uint8_t   mFastOpenCookieLength;                     ///< Length of `mFastOpenCookie` in bytes (0 for request).
    bool      mHasMss;                                   ///< Whether the MSS option is present.
    bool      mHasWindowScale;                           ///< Whether the Window Scale option is present.
    bool      mHasSackPermitted;                         ///< Whether the SACK-Permitted option is present.
    bool      mHasTimestamps;                            ///< Whether the Timestamps option is present.
    bool      mHasFastOpen;                              ///< Whether the TCP Fast Open option is present.

private:
    static constexpr uint8_t kOptionWordSize            = 4;
    static constexpr uint8_t kOptionHeaderLength        = 2;
    static constexpr uint8_t kMssOptionLength           = 4;
    static constexpr uint8_t kWindowScaleOptionLength   = 3;
    static constexpr uint8_t kSackPermittedOptionLength = 2;
    static constexpr uint8_t kSackBlockLength           = 8;
    static constexpr uint8_t kTimestampsOptionLength    = 10;

    static bool    IsValidFastOpenCookieLength(uint8_t aLength);
    static uint8_t AlignFor32BitPayload(uint16_t aOffset);
};

/**
 * @}
 */

} // namespace Ip6
} // namespace ot

#endif // OPENTHREAD_CONFIG_TCP_ENABLE

#endif // OT_CORE_NET_TCP6_OPTIONS_HPP_
