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

#include "nexus_tcp_utils.hpp"

#include <string.h>

#include "nexus_utils.hpp"
#include "common/code_utils.hpp"
#include "common/encoding.hpp"
#include "common/numeric_limits.hpp"

namespace ot {
namespace Nexus {

static uint16_t ComputeIp6OnesComplementSum(const Ip6::Address &aSource,
                                            const Ip6::Address &aDestination,
                                            uint8_t             aNextHeader,
                                            const uint8_t      *aPayload,
                                            uint16_t            aPayloadLen)
{
    uint32_t sum = 0;

    auto addBytes = [&sum](const uint8_t *aData, uint16_t aLen) {
        uint16_t i = 0;

        for (; (i + 1) < aLen; i += 2)
        {
            sum += (static_cast<uint32_t>(aData[i]) << 8) | aData[i + 1];
        }

        if (i < aLen)
        {
            sum += static_cast<uint32_t>(aData[i]) << 8;
        }
    };

    VerifyOrQuit((aPayload != nullptr) || (aPayloadLen == 0));

    addBytes(aSource.GetBytes(), sizeof(Ip6::Address));
    addBytes(aDestination.GetBytes(), sizeof(Ip6::Address));
    sum += aPayloadLen;
    sum += aNextHeader;

    if (aPayloadLen > 0)
    {
        addBytes(aPayload, aPayloadLen);
    }

    while ((sum >> 16) != 0)
    {
        sum = (sum & 0xffffu) + (sum >> 16);
    }

    return static_cast<uint16_t>(sum);
}

static void AppendUint16Be(std::vector<uint8_t> &aOut, uint16_t aValue)
{
    aOut.push_back(static_cast<uint8_t>(aValue >> 8));
    aOut.push_back(static_cast<uint8_t>(aValue & 0xffu));
}

static void AppendUint32Be(std::vector<uint8_t> &aOut, uint32_t aValue)
{
    aOut.push_back(static_cast<uint8_t>((aValue >> 24) & 0xffu));
    aOut.push_back(static_cast<uint8_t>((aValue >> 16) & 0xffu));
    aOut.push_back(static_cast<uint8_t>((aValue >> 8) & 0xffu));
    aOut.push_back(static_cast<uint8_t>(aValue & 0xffu));
}

static bool ReadIp6Header(const std::vector<uint8_t> &aPacket, Ip6::Header &aHeader)
{
    bool ok = false;

    VerifyOrExit(aPacket.size() >= sizeof(Ip6::Header));
    memcpy(&aHeader, aPacket.data(), sizeof(aHeader));
    VerifyOrExit(aHeader.IsVersion6());
    ok = true;

exit:
    return ok;
}

uint16_t ComputeIp6Checksum(const Ip6::Address &aSource,
                            const Ip6::Address &aDestination,
                            uint8_t             aNextHeader,
                            const uint8_t      *aPayload,
                            uint16_t            aPayloadLen)
{
    uint16_t sum = ComputeIp6OnesComplementSum(aSource, aDestination, aNextHeader, aPayload, aPayloadLen);

    return (sum == 0xffffu) ? 0xffffu : static_cast<uint16_t>(~sum);
}

bool VerifyIp6TcpChecksum(const uint8_t *aPacket, size_t aLength)
{
    bool        valid = false;
    Ip6::Header header;
    uint16_t    payloadLen;

    VerifyOrExit((aPacket != nullptr) && (aLength >= sizeof(Ip6::Header) + sizeof(Ip6::TcpHeader)));
    VerifyOrExit(aLength <= NumericLimits<uint16_t>::kMax);

    memcpy(&header, aPacket, sizeof(header));
    VerifyOrExit(header.IsVersion6());
    VerifyOrExit(header.GetNextHeader() == Ip6::kProtoTcp);

    payloadLen = header.GetPayloadLength();
    VerifyOrExit(static_cast<size_t>(sizeof(Ip6::Header)) + payloadLen == aLength);
    VerifyOrExit(payloadLen >= sizeof(Ip6::TcpHeader));

    valid = (ComputeIp6OnesComplementSum(header.GetSource(), header.GetDestination(), Ip6::kProtoTcp,
                                         aPacket + sizeof(Ip6::Header), payloadLen) == 0xffffu);

exit:
    return valid;
}

bool VerifyIp6TcpChecksum(const std::vector<uint8_t> &aPacket)
{
    return VerifyIp6TcpChecksum(aPacket.data(), aPacket.size());
}

bool RecomputeIp6TcpChecksum(std::vector<uint8_t> &aPacket, bool aCorruptChecksum)
{
    bool        ok = false;
    Ip6::Header header;
    uint16_t    tcpLen;
    uint8_t     tcpHeaderLen;
    uint16_t    checksum;

    VerifyOrExit((aPacket.size() >= sizeof(Ip6::Header) + sizeof(Ip6::TcpHeader)) &&
                 (aPacket.size() <= NumericLimits<uint16_t>::kMax));
    VerifyOrExit(ReadIp6Header(aPacket, header));
    VerifyOrExit(header.GetNextHeader() == Ip6::kProtoTcp);

    tcpLen       = static_cast<uint16_t>(aPacket.size() - sizeof(Ip6::Header));
    tcpHeaderLen = static_cast<uint8_t>((aPacket[sizeof(Ip6::Header) + 12] >> 4) * 4);
    VerifyOrExit((tcpHeaderLen >= sizeof(Ip6::TcpHeader)) && (tcpHeaderLen <= tcpLen));

    header.SetPayloadLength(tcpLen);
    memcpy(aPacket.data(), &header, sizeof(header));

    BigEndian::WriteUint16(0, &aPacket[sizeof(Ip6::Header) + Ip6::TcpHeader::kChecksumFieldOffset]);

    checksum = ComputeIp6Checksum(header.GetSource(), header.GetDestination(), Ip6::kProtoTcp,
                                  aPacket.data() + sizeof(Ip6::Header), tcpLen);

    if (aCorruptChecksum)
    {
        // Flipping bit 0 guarantees the one's-complement sum cannot remain 0xffff (even when checksum is
        // 0x0000/0xffff).
        checksum ^= 0x0001u;
    }

    BigEndian::WriteUint16(checksum, &aPacket[sizeof(Ip6::Header) + Ip6::TcpHeader::kChecksumFieldOffset]);
    ok = true;

exit:
    return ok;
}

bool GetIp6TrafficClass(const std::vector<uint8_t> &aPacket, uint8_t &aTrafficClass)
{
    bool        ok = false;
    Ip6::Header header;

    VerifyOrExit(ReadIp6Header(aPacket, header));
    aTrafficClass = header.GetTrafficClass();
    ok            = true;

exit:
    return ok;
}

bool SetIp6TrafficClass(std::vector<uint8_t> &aPacket, uint8_t aTrafficClass)
{
    bool        ok = false;
    Ip6::Header header;

    VerifyOrExit(ReadIp6Header(aPacket, header));
    header.SetTrafficClass(aTrafficClass);
    memcpy(aPacket.data(), &header, sizeof(header));
    ok = true;

exit:
    return ok;
}

bool GetIp6Dscp(const std::vector<uint8_t> &aPacket, uint8_t &aDscp)
{
    bool        ok = false;
    Ip6::Header header;

    VerifyOrExit(ReadIp6Header(aPacket, header));
    aDscp = header.GetDscp();
    ok    = true;

exit:
    return ok;
}

bool SetIp6Dscp(std::vector<uint8_t> &aPacket, uint8_t aDscp)
{
    bool        ok = false;
    Ip6::Header header;

    VerifyOrExit(ReadIp6Header(aPacket, header));
    header.SetDscp(aDscp);
    memcpy(aPacket.data(), &header, sizeof(header));
    ok = true;

exit:
    return ok;
}

bool GetIp6Ecn(const std::vector<uint8_t> &aPacket, Ip6::Ecn &aEcn)
{
    bool        ok = false;
    Ip6::Header header;

    VerifyOrExit(ReadIp6Header(aPacket, header));
    aEcn = header.GetEcn();
    ok   = true;

exit:
    return ok;
}

bool SetIp6Ecn(std::vector<uint8_t> &aPacket, Ip6::Ecn aEcn)
{
    bool        ok = false;
    Ip6::Header header;

    VerifyOrExit(ReadIp6Header(aPacket, header));
    header.SetEcn(aEcn);
    memcpy(aPacket.data(), &header, sizeof(header));
    ok = true;

exit:
    return ok;
}

std::vector<uint8_t> BuildRawIp6Packet(const Ip6::Address &aSource,
                                       const Ip6::Address &aDestination,
                                       uint8_t             aNextHeader,
                                       const uint8_t      *aPayload,
                                       uint16_t            aPayloadLen,
                                       uint8_t             aHopLimit,
                                       uint8_t             aTrafficClass)
{
    Ip6::Header          ip6Header;
    std::vector<uint8_t> packet(static_cast<size_t>(sizeof(Ip6::Header)) + aPayloadLen);

    VerifyOrQuit((aPayload != nullptr) || (aPayloadLen == 0));

    ip6Header.Clear();
    ip6Header.InitVersionTrafficClassFlow();
    ip6Header.SetTrafficClass(aTrafficClass);
    ip6Header.SetPayloadLength(aPayloadLen);
    ip6Header.SetNextHeader(aNextHeader);
    ip6Header.SetHopLimit(aHopLimit);
    ip6Header.SetSource(aSource);
    ip6Header.SetDestination(aDestination);

    memcpy(packet.data(), &ip6Header, sizeof(ip6Header));

    if (aPayloadLen > 0)
    {
        memcpy(packet.data() + sizeof(ip6Header), aPayload, aPayloadLen);
    }

    return packet;
}

bool EncodeTcpOptions(const TcpOptions           &aOptions,
                      std::vector<uint8_t>       &aOutBytes,
                      const std::vector<uint8_t> *aExtraRawOptions)
{
    bool ok = false;

    aOutBytes.clear();

    VerifyOrExit(aOptions.mNopCount <= kMaxTcpOptionsSize);
    aOutBytes.insert(aOutBytes.end(), aOptions.mNopCount, kTcpOptionNop);

    if (aOptions.mHasMss)
    {
        aOutBytes.push_back(kTcpOptionMss);
        aOutBytes.push_back(4);
        AppendUint16Be(aOutBytes, aOptions.mMss);
    }

    if (aOptions.mHasWScale)
    {
        aOutBytes.push_back(kTcpOptionWScale);
        aOutBytes.push_back(3);
        aOutBytes.push_back(aOptions.mWScale);
    }

    if (aOptions.mHasSackPermitted)
    {
        aOutBytes.push_back(kTcpOptionSackPermitted);
        aOutBytes.push_back(2);
    }

    if (aOptions.mHasTimestamp)
    {
        aOutBytes.push_back(kTcpOptionTimestamp);
        aOutBytes.push_back(10);
        AppendUint32Be(aOutBytes, aOptions.mTsVal);
        AppendUint32Be(aOutBytes, aOptions.mTsEcr);
    }

    if (!aOptions.mSackBlocks.empty())
    {
        VerifyOrExit(aOptions.mSackBlocks.size() <= kMaxTcpSackBlocks);

        aOutBytes.push_back(kTcpOptionSack);
        aOutBytes.push_back(static_cast<uint8_t>(2 + (aOptions.mSackBlocks.size() * 8)));

        for (const TcpSackBlock &block : aOptions.mSackBlocks)
        {
            AppendUint32Be(aOutBytes, block.mLeftEdge);
            AppendUint32Be(aOutBytes, block.mRightEdge);
        }
    }

    if (aOptions.mHasFastOpen)
    {
        VerifyOrExit(aOptions.mFastOpenCookie.size() <= (kMaxTcpOptionsSize - 2));

        aOutBytes.push_back(kTcpOptionFastOpen);
        aOutBytes.push_back(static_cast<uint8_t>(2 + aOptions.mFastOpenCookie.size()));
        aOutBytes.insert(aOutBytes.end(), aOptions.mFastOpenCookie.begin(), aOptions.mFastOpenCookie.end());
    }

    if ((aExtraRawOptions != nullptr) && !aExtraRawOptions->empty())
    {
        VerifyOrExit(aExtraRawOptions->size() <= kMaxTcpOptionsSize);
        aOutBytes.insert(aOutBytes.end(), aExtraRawOptions->begin(), aExtraRawOptions->end());
    }

    if (aOptions.mHasEol)
    {
        aOutBytes.push_back(kTcpOptionEol);
    }

    VerifyOrExit(aOutBytes.size() <= kMaxTcpOptionsSize);

    while ((aOutBytes.size() % 4) != 0)
    {
        aOutBytes.push_back(kTcpOptionEol);
    }

    ok = true;

exit:
    if (!ok)
    {
        aOutBytes.clear();
    }

    return ok;
}

bool ParseTcpOptions(const uint8_t *aBytes, size_t aLength, TcpOptions &aOutOptions)
{
    bool   ok = false;
    size_t i  = 0;

    aOutOptions = TcpOptions{};

    if (aLength == 0)
    {
        ExitNow(ok = true);
    }

    VerifyOrExit(aBytes != nullptr);

    while (i < aLength)
    {
        uint8_t kind = aBytes[i];
        uint8_t optLen;

        if (kind == kTcpOptionEol)
        {
            aOutOptions.mHasEol = true;
            break;
        }

        if (kind == kTcpOptionNop)
        {
            if (aOutOptions.mNopCount < NumericLimits<uint8_t>::kMax)
            {
                aOutOptions.mNopCount++;
            }

            i++;
            continue;
        }

        VerifyOrExit((i + 1) < aLength);
        optLen = aBytes[i + 1];
        VerifyOrExit((optLen >= 2) && (optLen <= (aLength - i)));

        switch (kind)
        {
        case kTcpOptionMss:
            VerifyOrExit(optLen == 4);
            aOutOptions.mHasMss = true;
            aOutOptions.mMss    = BigEndian::ReadUint16(&aBytes[i + 2]);
            break;

        case kTcpOptionWScale:
            VerifyOrExit(optLen == 3);
            aOutOptions.mHasWScale = true;
            aOutOptions.mWScale    = aBytes[i + 2];
            break;

        case kTcpOptionSackPermitted:
            VerifyOrExit(optLen == 2);
            aOutOptions.mHasSackPermitted = true;
            break;

        case kTcpOptionSack:
            VerifyOrExit((optLen >= 10) && (((optLen - 2) % 8) == 0));

            for (uint8_t offset = 2; offset < optLen; offset += 8)
            {
                TcpSackBlock block;

                block.mLeftEdge  = BigEndian::ReadUint32(&aBytes[i + offset]);
                block.mRightEdge = BigEndian::ReadUint32(&aBytes[i + offset + 4]);
                aOutOptions.mSackBlocks.push_back(block);
            }
            break;

        case kTcpOptionTimestamp:
            VerifyOrExit(optLen == 10);
            aOutOptions.mHasTimestamp = true;
            aOutOptions.mTsVal        = BigEndian::ReadUint32(&aBytes[i + 2]);
            aOutOptions.mTsEcr        = BigEndian::ReadUint32(&aBytes[i + 6]);
            break;

        case kTcpOptionFastOpen:
            aOutOptions.mHasFastOpen = true;
            aOutOptions.mFastOpenCookie.assign(aBytes + i + 2, aBytes + i + optLen);
            break;

        default:
            break;
        }

        i += optLen;
    }

    ok = true;

exit:
    if (!ok)
    {
        aOutOptions = TcpOptions{};
    }

    return ok;
}

std::vector<uint8_t> BuildIp6TcpPacket(const TcpPacketParams &aParams)
{
    std::vector<uint8_t> optionBytes;
    uint32_t             tcpHeaderLen;
    uint32_t             tcpLen;
    std::vector<uint8_t> tcpSegment;
    uint16_t             checksum;
    uint8_t              trafficClass;

    VerifyOrQuit((aParams.mPayload != nullptr) || (aParams.mPayloadLen == 0));
    VerifyOrQuit(EncodeTcpOptions(aParams.mOptions, optionBytes, &aParams.mExtraRawOptions));

    tcpHeaderLen = static_cast<uint32_t>(sizeof(Ip6::TcpHeader) + optionBytes.size());
    tcpLen       = tcpHeaderLen + aParams.mPayloadLen;
    VerifyOrQuit((static_cast<uint32_t>(sizeof(Ip6::Header)) + tcpLen) <= NumericLimits<uint16_t>::kMax);

    tcpSegment.assign(tcpLen, 0);

    BigEndian::WriteUint16(aParams.mSrcPort, &tcpSegment[0]);
    BigEndian::WriteUint16(aParams.mDstPort, &tcpSegment[2]);
    BigEndian::WriteUint32(aParams.mSeq, &tcpSegment[4]);
    BigEndian::WriteUint32(aParams.mAck, &tcpSegment[8]);
    tcpSegment[12] = static_cast<uint8_t>((tcpHeaderLen / 4) << 4);
    tcpSegment[13] = aParams.mFlags;
    BigEndian::WriteUint16(aParams.mWindow, &tcpSegment[14]);
    BigEndian::WriteUint16(0, &tcpSegment[16]);
    BigEndian::WriteUint16(aParams.mUrgentPointer, &tcpSegment[18]);

    if (!optionBytes.empty())
    {
        memcpy(&tcpSegment[sizeof(Ip6::TcpHeader)], optionBytes.data(), optionBytes.size());
    }

    if (aParams.mPayloadLen > 0)
    {
        memcpy(&tcpSegment[tcpHeaderLen], aParams.mPayload, aParams.mPayloadLen);
    }

    checksum = ComputeIp6Checksum(aParams.mSource, aParams.mDestination, Ip6::kProtoTcp, tcpSegment.data(),
                                  static_cast<uint16_t>(tcpLen));

    if (aParams.mCorruptChecksum)
    {
        checksum ^= 0x0001u;
    }

    BigEndian::WriteUint16(checksum, &tcpSegment[Ip6::TcpHeader::kChecksumFieldOffset]);

    trafficClass = static_cast<uint8_t>(((aParams.mDscp & 0x3fu) << 2) | (static_cast<uint8_t>(aParams.mEcn) & 0x03u));

    return BuildRawIp6Packet(aParams.mSource, aParams.mDestination, Ip6::kProtoTcp, tcpSegment.data(),
                             static_cast<uint16_t>(tcpLen), aParams.mHopLimit, trafficClass);
}

std::vector<uint8_t> BuildIp6TcpPacket(const Ip6::Address &aSource,
                                       const Ip6::Address &aDestination,
                                       uint16_t            aSrcPort,
                                       uint16_t            aDstPort,
                                       uint32_t            aSeq,
                                       uint32_t            aAck,
                                       uint8_t             aFlags,
                                       uint16_t            aWindow,
                                       const uint8_t      *aPayload,
                                       uint16_t            aPayloadLen,
                                       bool                aCorruptChecksum)
{
    TcpPacketParams params;

    params.mSource          = aSource;
    params.mDestination     = aDestination;
    params.mSrcPort         = aSrcPort;
    params.mDstPort         = aDstPort;
    params.mSeq             = aSeq;
    params.mAck             = aAck;
    params.mFlags           = aFlags;
    params.mWindow          = aWindow;
    params.mPayload         = aPayload;
    params.mPayloadLen      = aPayloadLen;
    params.mCorruptChecksum = aCorruptChecksum;

    return BuildIp6TcpPacket(params);
}

bool ParseTcpPacket(const uint8_t *aBytes, size_t aLength, ParsedTcpPacket &aParsed)
{
    bool   ok        = false;
    size_t tcpOffset = sizeof(Ip6::Header);
    size_t payloadOffset;
    size_t optionsLen;

    aParsed = ParsedTcpPacket{};

    VerifyOrExit((aBytes != nullptr) && (aLength >= sizeof(Ip6::Header) + sizeof(Ip6::TcpHeader)) &&
                 (aLength <= NumericLimits<uint16_t>::kMax));

    memcpy(&aParsed.mIp6Header, aBytes, sizeof(Ip6::Header));
    VerifyOrExit(aParsed.mIp6Header.IsVersion6());
    VerifyOrExit(aParsed.mIp6Header.GetNextHeader() == Ip6::kProtoTcp);
    VerifyOrExit(static_cast<size_t>(sizeof(Ip6::Header)) + aParsed.mIp6Header.GetPayloadLength() == aLength);

    aParsed.mTrafficClass  = aParsed.mIp6Header.GetTrafficClass();
    aParsed.mDscp          = aParsed.mIp6Header.GetDscp();
    aParsed.mEcn           = aParsed.mIp6Header.GetEcn();
    aParsed.mSrcPort       = BigEndian::ReadUint16(&aBytes[tcpOffset + 0]);
    aParsed.mDstPort       = BigEndian::ReadUint16(&aBytes[tcpOffset + 2]);
    aParsed.mSeq           = BigEndian::ReadUint32(&aBytes[tcpOffset + 4]);
    aParsed.mAck           = BigEndian::ReadUint32(&aBytes[tcpOffset + 8]);
    aParsed.mHeaderLen     = static_cast<uint8_t>((aBytes[tcpOffset + 12] >> 4) * 4);
    aParsed.mFlags         = aBytes[tcpOffset + 13];
    aParsed.mWindow        = BigEndian::ReadUint16(&aBytes[tcpOffset + 14]);
    aParsed.mChecksum      = BigEndian::ReadUint16(&aBytes[tcpOffset + 16]);
    aParsed.mUrgentPointer = BigEndian::ReadUint16(&aBytes[tcpOffset + 18]);

    VerifyOrExit(aParsed.mHeaderLen >= sizeof(Ip6::TcpHeader));
    payloadOffset = tcpOffset + aParsed.mHeaderLen;
    VerifyOrExit(payloadOffset <= aLength);

    optionsLen = aParsed.mHeaderLen - sizeof(Ip6::TcpHeader);

    if (optionsLen > 0)
    {
        size_t optionsOffset = tcpOffset + sizeof(Ip6::TcpHeader);

        aParsed.mRawOptions.assign(aBytes + optionsOffset, aBytes + optionsOffset + optionsLen);
        aParsed.mOptionsValid =
            ParseTcpOptions(aParsed.mRawOptions.data(), aParsed.mRawOptions.size(), aParsed.mOptions);
    }
    else
    {
        aParsed.mOptionsValid = true;
    }

    aParsed.mPayload.assign(aBytes + payloadOffset, aBytes + aLength);
    aParsed.mChecksumValid = VerifyIp6TcpChecksum(aBytes, aLength);
    ok                     = true;

exit:
    if (!ok)
    {
        aParsed = ParsedTcpPacket{};
    }

    return ok;
}

bool ParseTcpPacket(const std::vector<uint8_t> &aPacket, ParsedTcpPacket &aParsed)
{
    return ParseTcpPacket(aPacket.data(), aPacket.size(), aParsed);
}

bool ParseTcpFromMessage(const Message &aMessage, ParsedTcpPacket &aParsed)
{
    bool                 ok = false;
    std::vector<uint8_t> raw;

    aParsed = ParsedTcpPacket{};

    VerifyOrExit(aMessage.GetLength() >= sizeof(Ip6::Header) + sizeof(Ip6::TcpHeader));

    raw.resize(aMessage.GetLength());
    VerifyOrExit(aMessage.ReadBytes(0, raw.data(), static_cast<uint16_t>(raw.size())) == raw.size());

    ok = ParseTcpPacket(raw, aParsed);

exit:
    return ok;
}

} // namespace Nexus
} // namespace ot
