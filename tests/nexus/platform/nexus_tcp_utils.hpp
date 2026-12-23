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

#ifndef OT_NEXUS_PLATFORM_NEXUS_TCP_UTILS_HPP_
#define OT_NEXUS_PLATFORM_NEXUS_TCP_UTILS_HPP_

#include "openthread-core-config.h"

#include <stddef.h>
#include <stdint.h>
#include <vector>

#include "common/message.hpp"
#include "net/ip6_address.hpp"
#include "net/ip6_headers.hpp"
#include "net/ip6_types.hpp"

namespace ot {
namespace Nexus {

static constexpr uint8_t kTcpFlagFin = 0x01; ///< TCP FIN flag.
static constexpr uint8_t kTcpFlagSyn = 0x02; ///< TCP SYN flag.
static constexpr uint8_t kTcpFlagRst = 0x04; ///< TCP RST flag.
static constexpr uint8_t kTcpFlagPsh = 0x08; ///< TCP PSH flag.
static constexpr uint8_t kTcpFlagAck = 0x10; ///< TCP ACK flag.
static constexpr uint8_t kTcpFlagUrg = 0x20; ///< TCP URG flag.
static constexpr uint8_t kTcpFlagEce = 0x40; ///< TCP ECE flag (RFC 3168).
static constexpr uint8_t kTcpFlagCwr = 0x80; ///< TCP CWR flag (RFC 3168).

static constexpr uint8_t kTcpOptionEol           = 0;  ///< TCP End of Option List (EOL).
static constexpr uint8_t kTcpOptionNop           = 1;  ///< TCP No-Operation (NOP).
static constexpr uint8_t kTcpOptionMss           = 2;  ///< TCP Maximum Segment Size (MSS).
static constexpr uint8_t kTcpOptionWScale        = 3;  ///< TCP Window Scale (RFC 7323).
static constexpr uint8_t kTcpOptionSackPermitted = 4;  ///< TCP SACK-Permitted (RFC 2018).
static constexpr uint8_t kTcpOptionSack          = 5;  ///< TCP SACK blocks (RFC 2018).
static constexpr uint8_t kTcpOptionTimestamp     = 8;  ///< TCP Timestamps (RFC 7323).
static constexpr uint8_t kTcpOptionFastOpen      = 34; ///< TCP Fast Open (RFC 7413).

static constexpr uint8_t kMaxTcpOptionsSize = 40; ///< Maximum TCP options region length in bytes.
static constexpr uint8_t kMaxTcpSackBlocks  = 4;  ///< Maximum SACK blocks that fit in a TCP header.

/**
 * Represents a single TCP SACK block (RFC 2018).
 */
struct TcpSackBlock
{
    uint32_t mLeftEdge  = 0; ///< Left sequence edge (inclusive).
    uint32_t mRightEdge = 0; ///< Right sequence edge (exclusive).
};

/**
 * Represents structured TCP header options for encoding or parsing.
 */
struct TcpOptions
{
    bool                      mHasMss           = false; ///< Whether MSS option is present.
    uint16_t                  mMss              = 0;     ///< Maximum Segment Size value.
    bool                      mHasWScale        = false; ///< Whether Window Scale option is present.
    uint8_t                   mWScale           = 0;     ///< Window Scale shift count.
    bool                      mHasSackPermitted = false; ///< Whether SACK-Permitted option is present.
    bool                      mHasTimestamp     = false; ///< Whether Timestamps option is present.
    uint32_t                  mTsVal            = 0;     ///< Timestamp Value (TSval).
    uint32_t                  mTsEcr            = 0;     ///< Timestamp Echo Reply (TSecr).
    std::vector<TcpSackBlock> mSackBlocks;               ///< SACK blocks (empty if no SACK option).
    bool                      mHasFastOpen = false;      ///< Whether TCP Fast Open (TFO) option is present.
    std::vector<uint8_t>      mFastOpenCookie;           ///< TFO cookie bytes (empty = TFO cookie request).
    uint8_t                   mNopCount = 0;             ///< Leading NOP count on build; observed NOP count on parse.
    bool                      mHasEol   = false;         ///< Emit explicit EOL on build; EOL encountered on parse.
};

/**
 * Parameters for constructing a raw IPv6+TCP wire packet.
 */
struct TcpPacketParams
{
    Ip6::Address         mSource{};                              ///< IPv6 source address.
    Ip6::Address         mDestination{};                         ///< IPv6 destination address.
    uint8_t              mHopLimit      = Ip6::kDefaultHopLimit; ///< IPv6 Hop Limit.
    uint8_t              mDscp          = 0;                     ///< 6-bit IPv6 DSCP value.
    Ip6::Ecn             mEcn           = Ip6::kEcnNotCapable;   ///< 2-bit IPv6 ECN codepoint.
    uint16_t             mSrcPort       = 0;                     ///< TCP source port.
    uint16_t             mDstPort       = 0;                     ///< TCP destination port.
    uint32_t             mSeq           = 0;                     ///< TCP sequence number.
    uint32_t             mAck           = 0;                     ///< TCP acknowledgment number.
    uint8_t              mFlags         = 0;                     ///< TCP control flags (`kTcpFlag*`).
    uint16_t             mWindow        = 0;                     ///< TCP receive window.
    uint16_t             mUrgentPointer = 0;                     ///< TCP urgent pointer.
    TcpOptions           mOptions;                               ///< Structured TCP options.
    std::vector<uint8_t> mExtraRawOptions;                       ///< Optional raw option bytes appended verbatim.
    const uint8_t       *mPayload         = nullptr;             ///< Optional TCP payload pointer.
    uint16_t             mPayloadLen      = 0;                   ///< TCP payload length in bytes.
    bool                 mCorruptChecksum = false;               ///< `true` to intentionally corrupt TCP checksum.
};

/**
 * Represents a parsed IPv6+TCP wire packet.
 */
struct ParsedTcpPacket
{
    Ip6::Header          mIp6Header{};                         ///< Parsed IPv6 header.
    uint8_t              mTrafficClass  = 0;                   ///< 8-bit IPv6 Traffic Class (DSCP << 2 | ECN).
    uint8_t              mDscp          = 0;                   ///< 6-bit IPv6 DSCP value.
    Ip6::Ecn             mEcn           = Ip6::kEcnNotCapable; ///< 2-bit IPv6 ECN codepoint.
    uint16_t             mSrcPort       = 0;                   ///< TCP source port.
    uint16_t             mDstPort       = 0;                   ///< TCP destination port.
    uint32_t             mSeq           = 0;                   ///< TCP sequence number.
    uint32_t             mAck           = 0;                   ///< TCP acknowledgment number.
    uint8_t              mHeaderLen     = 0;                   ///< TCP header length in bytes (including options).
    uint8_t              mFlags         = 0;                   ///< TCP control flags (`kTcpFlag*`).
    uint16_t             mWindow        = 0;                   ///< TCP receive window.
    uint16_t             mChecksum      = 0;                   ///< TCP checksum field from wire header.
    uint16_t             mUrgentPointer = 0;                   ///< TCP urgent pointer.
    bool                 mChecksumValid = false;               ///< `true` if IPv6+TCP checksum is valid.
    bool                 mOptionsValid  = false;               ///< `true` if TCP options parsed without error.
    TcpOptions           mOptions;                             ///< Parsed structured TCP options.
    std::vector<uint8_t> mRawOptions;                          ///< Raw bytes of the TCP options region.
    std::vector<uint8_t> mPayload;                             ///< TCP payload bytes.
};

/**
 * Computes the IPv6 upper-layer one's-complement checksum (RFC 8200).
 *
 * @param[in] aSource       IPv6 source address.
 * @param[in] aDestination  IPv6 destination address.
 * @param[in] aNextHeader   Upper-layer protocol number (e.g., `Ip6::kProtoTcp`).
 * @param[in] aPayload      Pointer to upper-layer segment bytes (with checksum field zeroed).
 * @param[in] aPayloadLen   Length of @p aPayload in bytes.
 *
 * @returns The 16-bit IPv6 upper-layer checksum in host byte order.
 */
uint16_t ComputeIp6Checksum(const Ip6::Address &aSource,
                            const Ip6::Address &aDestination,
                            uint8_t             aNextHeader,
                            const uint8_t      *aPayload,
                            uint16_t            aPayloadLen);

/**
 * Verifies the IPv6+TCP checksum of a raw IPv6 packet buffer.
 *
 * @param[in] aPacket  Pointer to raw IPv6 packet bytes.
 * @param[in] aLength  Length of @p aPacket in bytes.
 *
 * @retval TRUE   The buffer is a valid IPv6 TCP packet with a valid TCP checksum.
 * @retval FALSE  The buffer is malformed or the TCP checksum is invalid.
 */
bool VerifyIp6TcpChecksum(const uint8_t *aPacket, size_t aLength);

/**
 * Verifies the IPv6+TCP checksum of a raw IPv6 packet vector.
 *
 * @param[in] aPacket  Raw IPv6 packet bytes.
 *
 * @retval TRUE   @p aPacket is a valid IPv6 TCP packet with a valid TCP checksum.
 * @retval FALSE  @p aPacket is malformed or the TCP checksum is invalid.
 */
bool VerifyIp6TcpChecksum(const std::vector<uint8_t> &aPacket);

/**
 * Updates the IPv6 Payload Length and recomputes the TCP checksum in place.
 *
 * @param[in,out] aPacket           Raw IPv6+TCP packet bytes to update.
 * @param[in]     aCorruptChecksum  `true` to intentionally write an invalid TCP checksum.
 *
 * @retval TRUE   Successfully updated the IPv6 Payload Length and TCP checksum.
 * @retval FALSE  @p aPacket is not a well-formed IPv6+TCP packet.
 */
bool RecomputeIp6TcpChecksum(std::vector<uint8_t> &aPacket, bool aCorruptChecksum = false);

/**
 * Reads the 8-bit Traffic Class field from a raw IPv6 packet.
 *
 * @param[in]  aPacket        Raw IPv6 packet bytes.
 * @param[out] aTrafficClass  Receives the 8-bit Traffic Class value.
 *
 * @retval TRUE   Successfully read Traffic Class.
 * @retval FALSE  @p aPacket is too short or does not have IPv6 version 6.
 */
bool GetIp6TrafficClass(const std::vector<uint8_t> &aPacket, uint8_t &aTrafficClass);

/**
 * Writes the 8-bit Traffic Class field in a raw IPv6 packet in place.
 *
 * @param[in,out] aPacket        Raw IPv6 packet bytes.
 * @param[in]     aTrafficClass  The 8-bit Traffic Class value to write.
 *
 * @retval TRUE   Successfully updated Traffic Class.
 * @retval FALSE  @p aPacket is too short or does not have IPv6 version 6.
 */
bool SetIp6TrafficClass(std::vector<uint8_t> &aPacket, uint8_t aTrafficClass);

/**
 * Reads the 6-bit DSCP field from a raw IPv6 packet.
 *
 * @param[in]  aPacket  Raw IPv6 packet bytes.
 * @param[out] aDscp    Receives the 6-bit DSCP value.
 *
 * @retval TRUE   Successfully read DSCP.
 * @retval FALSE  @p aPacket is too short or does not have IPv6 version 6.
 */
bool GetIp6Dscp(const std::vector<uint8_t> &aPacket, uint8_t &aDscp);

/**
 * Writes the 6-bit DSCP field in a raw IPv6 packet in place without altering ECN bits.
 *
 * @param[in,out] aPacket  Raw IPv6 packet bytes.
 * @param[in]     aDscp    The 6-bit DSCP value to write.
 *
 * @retval TRUE   Successfully updated DSCP.
 * @retval FALSE  @p aPacket is too short or does not have IPv6 version 6.
 */
bool SetIp6Dscp(std::vector<uint8_t> &aPacket, uint8_t aDscp);

/**
 * Reads the 2-bit ECN codepoint from a raw IPv6 packet.
 *
 * @param[in]  aPacket  Raw IPv6 packet bytes.
 * @param[out] aEcn     Receives the 2-bit ECN value.
 *
 * @retval TRUE   Successfully read ECN.
 * @retval FALSE  @p aPacket is too short or does not have IPv6 version 6.
 */
bool GetIp6Ecn(const std::vector<uint8_t> &aPacket, Ip6::Ecn &aEcn);

/**
 * Writes the 2-bit ECN codepoint in a raw IPv6 packet in place without altering DSCP bits.
 *
 * @param[in,out] aPacket  Raw IPv6 packet bytes.
 * @param[in]     aEcn     The 2-bit ECN codepoint (`kEcnNotCapable`, `kEcnCapable0`, `kEcnCapable1`, `kEcnMarked`).
 *
 * @retval TRUE   Successfully updated ECN.
 * @retval FALSE  @p aPacket is too short or does not have IPv6 version 6.
 */
bool SetIp6Ecn(std::vector<uint8_t> &aPacket, Ip6::Ecn aEcn);

/**
 * Builds a raw IPv6 packet with the specified header fields and payload.
 *
 * @param[in] aSource        IPv6 source address.
 * @param[in] aDestination   IPv6 destination address.
 * @param[in] aNextHeader    IPv6 Next Header value.
 * @param[in] aPayload       Pointer to payload bytes (may be `nullptr` when @p aPayloadLen is `0`).
 * @param[in] aPayloadLen    Payload length in bytes.
 * @param[in] aHopLimit      IPv6 Hop Limit.
 * @param[in] aTrafficClass  8-bit IPv6 Traffic Class value.
 *
 * @returns The serialized raw IPv6 packet bytes.
 */
std::vector<uint8_t> BuildRawIp6Packet(const Ip6::Address &aSource,
                                       const Ip6::Address &aDestination,
                                       uint8_t             aNextHeader,
                                       const uint8_t      *aPayload,
                                       uint16_t            aPayloadLen,
                                       uint8_t             aHopLimit     = Ip6::kDefaultHopLimit,
                                       uint8_t             aTrafficClass = 0);

/**
 * Encodes structured TCP options (plus optional raw option bytes) padded to a 4-byte boundary.
 *
 * @param[in]  aOptions          Structured TCP options to serialize.
 * @param[out] aOutBytes         Receives the encoded 4-byte-aligned option bytes (cleared on failure).
 * @param[in]  aExtraRawOptions  Optional raw option bytes appended before EOL/zero alignment padding.
 *
 * @retval TRUE   Successfully encoded options within `kMaxTcpOptionsSize` bytes.
 * @retval FALSE  Encoded options exceed `kMaxTcpOptionsSize` bytes or contain invalid block/cookie sizes.
 */
bool EncodeTcpOptions(const TcpOptions           &aOptions,
                      std::vector<uint8_t>       &aOutBytes,
                      const std::vector<uint8_t> *aExtraRawOptions = nullptr);

/**
 * Parses a TCP options wire buffer into structured fields.
 *
 * Unknown option kinds with valid TLV lengths are skipped. Parsing stops upon encountering EOL (`0`).
 *
 * @param[in]  aBytes       Pointer to the TCP options region bytes.
 * @param[in]  aLength      Length of the TCP options region in bytes.
 * @param[out] aOutOptions  Receives the parsed structured TCP options.
 *
 * @retval TRUE   Successfully parsed all options up to EOL or @p aLength.
 * @retval FALSE  Encountered a truncated or malformed TCP option length.
 */
bool ParseTcpOptions(const uint8_t *aBytes, size_t aLength, TcpOptions &aOutOptions);

/**
 * Builds a raw IPv6+TCP wire packet from structured parameters including Traffic Class and TCP options.
 *
 * @param[in] aParams  IPv6 and TCP header, option, and payload parameters.
 *
 * @returns The serialized raw IPv6+TCP packet bytes.
 */
std::vector<uint8_t> BuildIp6TcpPacket(const TcpPacketParams &aParams);

/**
 * Builds a raw IPv6+TCP wire packet with a standard 20-byte TCP header (no options).
 *
 * @param[in] aSource           IPv6 source address.
 * @param[in] aDestination      IPv6 destination address.
 * @param[in] aSrcPort          TCP source port.
 * @param[in] aDstPort          TCP destination port.
 * @param[in] aSeq              TCP sequence number.
 * @param[in] aAck              TCP acknowledgment number.
 * @param[in] aFlags            TCP control flags (`kTcpFlag*`).
 * @param[in] aWindow           TCP receive window.
 * @param[in] aPayload          Optional TCP payload pointer.
 * @param[in] aPayloadLen       TCP payload length in bytes.
 * @param[in] aCorruptChecksum  `true` to intentionally write an invalid TCP checksum.
 *
 * @returns The serialized raw IPv6+TCP packet bytes.
 */
std::vector<uint8_t> BuildIp6TcpPacket(const Ip6::Address &aSource,
                                       const Ip6::Address &aDestination,
                                       uint16_t            aSrcPort,
                                       uint16_t            aDstPort,
                                       uint32_t            aSeq,
                                       uint32_t            aAck,
                                       uint8_t             aFlags,
                                       uint16_t            aWindow,
                                       const uint8_t      *aPayload         = nullptr,
                                       uint16_t            aPayloadLen      = 0,
                                       bool                aCorruptChecksum = false);

/**
 * Parses a raw IPv6+TCP wire packet buffer into IPv6, TCP header, TCP options, and payload fields.
 *
 * @param[in]  aBytes   Pointer to raw IPv6 packet bytes.
 * @param[in]  aLength  Length of @p aBytes in bytes.
 * @param[out] aParsed  Receives the parsed packet fields.
 *
 * @retval TRUE   @p aBytes is a valid IPv6+TCP packet (inspect `aParsed.mOptionsValid` and `aParsed.mChecksumValid`
 *                for option and checksum validity).
 * @retval FALSE  @p aBytes is not an IPv6 TCP packet or has invalid IPv6/TCP header lengths.
 */
bool ParseTcpPacket(const uint8_t *aBytes, size_t aLength, ParsedTcpPacket &aParsed);

/**
 * Parses a raw IPv6+TCP wire packet vector into IPv6, TCP header, TCP options, and payload fields.
 *
 * @param[in]  aPacket  Raw IPv6 packet bytes.
 * @param[out] aParsed  Receives the parsed packet fields.
 *
 * @retval TRUE   @p aPacket is a valid IPv6+TCP packet.
 * @retval FALSE  @p aPacket is not an IPv6 TCP packet or has invalid IPv6/TCP header lengths.
 */
bool ParseTcpPacket(const std::vector<uint8_t> &aPacket, ParsedTcpPacket &aParsed);

/**
 * Parses an OpenThread `Message` containing an IPv6+TCP datagram starting at offset 0.
 *
 * @param[in]  aMessage  The IPv6 message to parse.
 * @param[out] aParsed   Receives the parsed packet fields.
 *
 * @retval TRUE   @p aMessage contains a valid IPv6+TCP packet.
 * @retval FALSE  @p aMessage does not contain a valid IPv6+TCP packet.
 */
bool ParseTcpFromMessage(const Message &aMessage, ParsedTcpPacket &aParsed);

} // namespace Nexus
} // namespace ot

#endif // OT_NEXUS_PLATFORM_NEXUS_TCP_UTILS_HPP_
