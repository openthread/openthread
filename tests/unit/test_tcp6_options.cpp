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

#include <string.h>

#include "common/encoding.hpp"
#include "common/message.hpp"
#include "common/owned_ptr.hpp"
#include "instance/instance.hpp"
#include "net/ip6_headers.hpp"
#include "net/tcp6_options.hpp"

namespace ot {
namespace Ip6 {

static void TestTcpHeader(void)
{
    static constexpr uint8_t kAllControlFlags[] = {
        TcpHeader::kFlagFin, TcpHeader::kFlagSyn, TcpHeader::kFlagRst, TcpHeader::kFlagPsh,
        TcpHeader::kFlagAck, TcpHeader::kFlagUrg, TcpHeader::kFlagEce, TcpHeader::kFlagCwr,
    };

    TcpHeader      header;
    const uint8_t *bytes = reinterpret_cast<const uint8_t *>(&header);

    printf("TestTcpHeader()\n");

    static_assert(sizeof(TcpHeader) == 20, "TcpHeader must be 20 bytes");
    VerifyOrQuit(TcpHeader::kMinHeaderLength == 20);
    VerifyOrQuit(TcpHeader::kMaxHeaderLength == 60);
    VerifyOrQuit(TcpHeader::kMaxOptionsLength == 40);
    VerifyOrQuit(TcpHeader::kChecksumFieldOffset == 16);

    header.Clear();
    VerifyOrQuit(header.GetSourcePort() == 0);
    VerifyOrQuit(header.GetDestinationPort() == 0);
    VerifyOrQuit(header.GetSequenceNumber() == 0);
    VerifyOrQuit(header.GetAcknowledgmentNumber() == 0);
    VerifyOrQuit(header.GetFlags() == 0);
    VerifyOrQuit(header.GetDataOffset() == 0);
    VerifyOrQuit(header.GetHeaderLength() == 0);
    VerifyOrQuit(header.GetControlFlags() == 0);
    VerifyOrQuit(header.GetWindow() == 0);
    VerifyOrQuit(header.GetChecksum() == 0);
    VerifyOrQuit(header.GetUrgentPointer() == 0);

    header.SetSourcePort(0x1234);
    header.SetDestinationPort(0x5678);
    header.SetSequenceNumber(0x11223344);
    header.SetAcknowledgmentNumber(0xaabbccdd);
    header.SetFlags(0x5012);
    header.SetWindow(0x4000);
    header.SetChecksum(0xbeef);
    header.SetUrgentPointer(0x002a);

    VerifyOrQuit(header.GetSourcePort() == 0x1234);
    VerifyOrQuit(header.GetDestinationPort() == 0x5678);
    VerifyOrQuit(header.GetSequenceNumber() == 0x11223344);
    VerifyOrQuit(header.GetAcknowledgmentNumber() == 0xaabbccdd);
    VerifyOrQuit(header.GetFlags() == 0x5012);
    VerifyOrQuit(header.GetDataOffset() == 5);
    VerifyOrQuit(header.GetHeaderLength() == 20);
    VerifyOrQuit(header.GetControlFlags() == (TcpHeader::kFlagSyn | TcpHeader::kFlagAck));
    VerifyOrQuit(header.GetWindow() == 0x4000);
    VerifyOrQuit(header.GetChecksum() == 0xbeef);
    VerifyOrQuit(header.GetUrgentPointer() == 0x002a);

    VerifyOrQuit(BigEndian::ReadUint16(&bytes[0]) == 0x1234);
    VerifyOrQuit(BigEndian::ReadUint16(&bytes[2]) == 0x5678);
    VerifyOrQuit(BigEndian::ReadUint32(&bytes[4]) == 0x11223344);
    VerifyOrQuit(BigEndian::ReadUint32(&bytes[8]) == 0xaabbccdd);
    VerifyOrQuit(bytes[12] == 0x50);
    VerifyOrQuit(bytes[13] == 0x12);
    VerifyOrQuit(BigEndian::ReadUint16(&bytes[14]) == 0x4000);
    VerifyOrQuit(BigEndian::ReadUint16(&bytes[TcpHeader::kChecksumFieldOffset]) == 0xbeef);
    VerifyOrQuit(BigEndian::ReadUint16(&bytes[18]) == 0x002a);

    header.SetFlags(0x0a00 | TcpHeader::kFlagSyn | TcpHeader::kFlagEce);
    for (uint8_t dataOffset = 5; dataOffset <= 15; dataOffset++)
    {
        header.SetDataOffset(dataOffset);
        VerifyOrQuit(header.GetDataOffset() == dataOffset);
        VerifyOrQuit(header.GetHeaderLength() == dataOffset * 4);
        VerifyOrQuit((header.GetFlags() & 0x0f00) == 0x0a00);
        VerifyOrQuit(header.GetControlFlags() == (TcpHeader::kFlagSyn | TcpHeader::kFlagEce));
    }

    for (uint8_t headerLen = TcpHeader::kMinHeaderLength; headerLen <= TcpHeader::kMaxHeaderLength;
         headerLen         = static_cast<uint8_t>(headerLen + 4))
    {
        header.SetHeaderLength(headerLen);
        VerifyOrQuit(header.GetHeaderLength() == headerLen);
        VerifyOrQuit(header.GetDataOffset() == headerLen / 4);
        VerifyOrQuit((header.GetFlags() & 0x0f00) == 0x0a00);
        VerifyOrQuit(header.GetControlFlags() == (TcpHeader::kFlagSyn | TcpHeader::kFlagEce));
    }

    header.SetDataOffset(0xf7);
    VerifyOrQuit(header.GetDataOffset() == 7);
    VerifyOrQuit((header.GetFlags() & 0x0f00) == 0x0a00);
    VerifyOrQuit(header.GetControlFlags() == (TcpHeader::kFlagSyn | TcpHeader::kFlagEce));

    header.SetFlags(0x8500);
    header.SetControlFlags(TcpHeader::kFlagFin | TcpHeader::kFlagPsh);
    VerifyOrQuit(header.GetDataOffset() == 8);
    VerifyOrQuit(header.GetHeaderLength() == 32);
    VerifyOrQuit((header.GetFlags() & 0x0f00) == 0x0500);
    VerifyOrQuit(header.GetControlFlags() == (TcpHeader::kFlagFin | TcpHeader::kFlagPsh));

    header.SetControlFlags(0);
    VerifyOrQuit(header.GetFlags() == 0x8500);
    VerifyOrQuit(header.GetControlFlags() == 0);
    VerifyOrQuit(!header.HasFlag(0xff));

    for (uint8_t flag : kAllControlFlags)
    {
        VerifyOrQuit(!header.HasFlag(flag));
        header.SetFlag(flag);
        VerifyOrQuit(header.HasFlag(flag));
        VerifyOrQuit(header.GetDataOffset() == 8);
        VerifyOrQuit((header.GetFlags() & 0x0f00) == 0x0500);
        header.ClearFlag(flag);
        VerifyOrQuit(!header.HasFlag(flag));
        VerifyOrQuit(header.GetFlags() == 0x8500);
    }

    header.SetFlag(TcpHeader::kFlagSyn | TcpHeader::kFlagAck);
    VerifyOrQuit(header.HasFlag(TcpHeader::kFlagSyn));
    VerifyOrQuit(header.HasFlag(TcpHeader::kFlagAck));
    VerifyOrQuit(header.GetFlags() == (0x8500 | TcpHeader::kFlagSyn | TcpHeader::kFlagAck));
    header.ClearFlag(TcpHeader::kFlagSyn);
    VerifyOrQuit(!header.HasFlag(TcpHeader::kFlagSyn));
    VerifyOrQuit(header.HasFlag(TcpHeader::kFlagAck));
    VerifyOrQuit(header.HasFlag(TcpHeader::kFlagSyn | TcpHeader::kFlagAck));
    VerifyOrQuit(!header.HasFlag(0));
    VerifyOrQuit(header.GetFlags() == (0x8500 | TcpHeader::kFlagAck));
    header.ClearFlag(TcpHeader::kFlagAck | TcpHeader::kFlagFin);
    VerifyOrQuit(header.GetControlFlags() == 0);
    VerifyOrQuit(header.GetFlags() == 0x8500);
}

#if OPENTHREAD_CONFIG_TCP_ENABLE

static otRadioFrame sRadioTxFrame;

extern "C" {

otRadioFrame *otPlatRadioGetTransmitBuffer(otInstance *aInstance)
{
    OT_UNUSED_VARIABLE(aInstance);

    return &sRadioTxFrame;
}

} // extern "C"

static void VerifyOptionsEqual(const TcpOptions &aExpected, const TcpOptions &aActual)
{
    VerifyOrQuit(aActual.mHasMss == aExpected.mHasMss);
    if (aExpected.mHasMss)
    {
        VerifyOrQuit(aActual.mMss == aExpected.mMss);
    }

    VerifyOrQuit(aActual.mHasWindowScale == aExpected.mHasWindowScale);
    if (aExpected.mHasWindowScale)
    {
        VerifyOrQuit(aActual.mWindowScale == aExpected.mWindowScale);
    }

    VerifyOrQuit(aActual.mHasSackPermitted == aExpected.mHasSackPermitted);

    VerifyOrQuit(aActual.mHasTimestamps == aExpected.mHasTimestamps);
    if (aExpected.mHasTimestamps)
    {
        VerifyOrQuit(aActual.mTsVal == aExpected.mTsVal);
        VerifyOrQuit(aActual.mTsEcr == aExpected.mTsEcr);
    }

    VerifyOrQuit(aActual.mSackBlockCount == aExpected.mSackBlockCount);
    for (uint8_t i = 0; i < aExpected.mSackBlockCount; i++)
    {
        VerifyOrQuit(aActual.mSackBlocks[i] == aExpected.mSackBlocks[i]);
    }

    VerifyOrQuit(aActual.mHasFastOpen == aExpected.mHasFastOpen);
    if (aExpected.mHasFastOpen)
    {
        VerifyOrQuit(aActual.mFastOpenCookieLength == aExpected.mFastOpenCookieLength);
        if (aExpected.mFastOpenCookieLength > 0)
        {
            VerifyOrQuit(memcmp(aActual.mFastOpenCookie, aExpected.mFastOpenCookie, aExpected.mFastOpenCookieLength) ==
                         0);
        }
    }
}

static void VerifyEncodeDecodeRoundTrip(const TcpOptions &aOptions, uint16_t aExpectedWireLength)
{
    uint8_t    buffer[TcpHeader::kMaxOptionsLength];
    uint16_t   encodedLength = 0xffff;
    TcpOptions parsed;

    memset(buffer, 0xaa, sizeof(buffer));

    VerifyOrQuit(aOptions.GetEncodedLength() == aExpectedWireLength);
    SuccessOrQuit(aOptions.Encode(buffer, sizeof(buffer), encodedLength));
    VerifyOrQuit(encodedLength == aExpectedWireLength);
    VerifyOrQuit((encodedLength % 4) == 0);

    SuccessOrQuit(parsed.Parse(buffer, encodedLength));
    VerifyOptionsEqual(aOptions, parsed);
}

static void TestTcpOptionsRoundTrip(void)
{
    TcpOptions options;
    TcpOptions parsed;
    uint8_t    buffer[TcpHeader::kMaxOptionsLength];
    uint16_t   encodedLength = 123;

    printf("TestTcpOptionsRoundTrip()\n");

    options.Clear();
    VerifyOrQuit(options.GetEncodedLength() == 0);
    SuccessOrQuit(options.Encode(nullptr, 0, encodedLength));
    VerifyOrQuit(encodedLength == 0);
    SuccessOrQuit(parsed.Parse(nullptr, 0));
    VerifyOptionsEqual(options, parsed);

    options.Clear();
    options.mHasMss = true;
    options.mMss    = TcpOptions::kThreadDefaultMss;
    VerifyEncodeDecodeRoundTrip(options, 4);

    options.Clear();
    options.mHasWindowScale = true;
    options.mWindowScale    = 7;
    VerifyEncodeDecodeRoundTrip(options, 4);
    memset(buffer, 0xaa, sizeof(buffer));
    SuccessOrQuit(options.Encode(buffer, sizeof(buffer), encodedLength));
    VerifyOrQuit(encodedLength == 4);
    VerifyOrQuit(buffer[3] == TcpOptions::kOptionEol);

    options.Clear();
    options.mHasSackPermitted = true;
    VerifyEncodeDecodeRoundTrip(options, 4);
    memset(buffer, 0xaa, sizeof(buffer));
    SuccessOrQuit(options.Encode(buffer, sizeof(buffer), encodedLength));
    VerifyOrQuit(encodedLength == 4);
    VerifyOrQuit(buffer[2] == TcpOptions::kOptionEol);
    VerifyOrQuit(buffer[3] == TcpOptions::kOptionEol);

    options.Clear();
    options.mHasTimestamps = true;
    options.mTsVal         = 0x01020304;
    options.mTsEcr         = 0x05060708;
    VerifyEncodeDecodeRoundTrip(options, 12);
    SuccessOrQuit(options.Encode(buffer, sizeof(buffer), encodedLength));
    VerifyOrQuit(buffer[0] == TcpOptions::kOptionNop);
    VerifyOrQuit(buffer[1] == TcpOptions::kOptionNop);
    VerifyOrQuit(buffer[2] == TcpOptions::kOptionTimestamps);
    VerifyOrQuit(buffer[3] == 10);
    VerifyOrQuit(BigEndian::ReadUint32(&buffer[4]) == 0x01020304);
    VerifyOrQuit(BigEndian::ReadUint32(&buffer[8]) == 0x05060708);

    for (uint8_t count = 1; count <= TcpOptions::kMaxSackBlocks; count++)
    {
        options.Clear();
        options.mSackBlockCount = count;
        for (uint8_t i = 0; i < count; i++)
        {
            options.mSackBlocks[i].mLeftEdge  = 1000u + (i * 200u);
            options.mSackBlocks[i].mRightEdge = 1100u + (i * 200u);
        }

        VerifyEncodeDecodeRoundTrip(options, static_cast<uint16_t>(4 + (count * 8)));
        SuccessOrQuit(options.Encode(buffer, sizeof(buffer), encodedLength));
        VerifyOrQuit(buffer[0] == TcpOptions::kOptionNop);
        VerifyOrQuit(buffer[1] == TcpOptions::kOptionNop);
        VerifyOrQuit(buffer[2] == TcpOptions::kOptionSack);
        VerifyOrQuit(buffer[3] == static_cast<uint8_t>(2 + (count * 8)));
        VerifyOrQuit(BigEndian::ReadUint32(&buffer[4]) == 1000u);
        VerifyOrQuit(BigEndian::ReadUint32(&buffer[8]) == 1100u);
    }

    VerifyOrQuit((TcpOptions::SackBlock{10, 20}) == (TcpOptions::SackBlock{10, 20}));
    VerifyOrQuit((TcpOptions::SackBlock{10, 20}) != (TcpOptions::SackBlock{10, 21}));
    VerifyOrQuit((TcpOptions::SackBlock{10, 20}) != (TcpOptions::SackBlock{11, 20}));

    options.Clear();
    options.mHasFastOpen          = true;
    options.mFastOpenCookieLength = 0;
    VerifyEncodeDecodeRoundTrip(options, 4);

    for (uint8_t cookieLen = TcpOptions::kMinFastOpenCookieLength; cookieLen <= TcpOptions::kMaxFastOpenCookieLength;
         cookieLen         = static_cast<uint8_t>(cookieLen + 2))
    {
        uint16_t expectedLen = static_cast<uint16_t>(((2 + cookieLen + 3) / 4) * 4);

        options.Clear();
        options.mHasFastOpen          = true;
        options.mFastOpenCookieLength = cookieLen;
        for (uint8_t i = 0; i < cookieLen; i++)
        {
            options.mFastOpenCookie[i] = static_cast<uint8_t>(0xa0 + i);
        }

        VerifyEncodeDecodeRoundTrip(options, expectedLen);
    }

    // Combined SYN options: MSS(4) + SACK-Permitted(2) + Timestamps(10) + WScale(3) + EOL(1) = 20 bytes.
    options.Clear();
    options.mHasMss           = true;
    options.mMss              = TcpOptions::kDefaultIp6Mss;
    options.mHasSackPermitted = true;
    options.mHasTimestamps    = true;
    options.mTsVal            = 0xdeadbeef;
    options.mTsEcr            = 0x00000000;
    options.mHasWindowScale   = true;
    options.mWindowScale      = 6;
    VerifyEncodeDecodeRoundTrip(options, 20);

    // Adding a 16-byte TFO cookie reaches the exact 40-byte TCP option limit (19 + 18 = 37 -> 40).
    options.mHasFastOpen          = true;
    options.mFastOpenCookieLength = TcpOptions::kMaxFastOpenCookieLength;
    for (uint8_t i = 0; i < TcpOptions::kMaxFastOpenCookieLength; i++)
    {
        options.mFastOpenCookie[i] = static_cast<uint8_t>(0x10 + i);
    }
    VerifyEncodeDecodeRoundTrip(options, 40);
    memset(buffer, 0xaa, sizeof(buffer));
    SuccessOrQuit(options.Encode(buffer, sizeof(buffer), encodedLength));
    VerifyOrQuit(encodedLength == 40);
    VerifyOrQuit(buffer[37] == TcpOptions::kOptionEol);
    VerifyOrQuit(buffer[38] == TcpOptions::kOptionEol);
    VerifyOrQuit(buffer[39] == TcpOptions::kOptionEol);

    // Combined ACK options: Timestamps(12) + 3 SACK blocks(28) = 40 bytes.
    options.Clear();
    options.mHasTimestamps  = true;
    options.mTsVal          = 0x11112222;
    options.mTsEcr          = 0x33334444;
    options.mSackBlockCount = 3;
    options.mSackBlocks[0]  = {100, 200};
    options.mSackBlocks[1]  = {400, 500};
    options.mSackBlocks[2]  = {700, 900};
    VerifyEncodeDecodeRoundTrip(options, 40);

    // AlignFor32BitPayload with offset % 4 == 1 (1 NOP) and offset % 4 == 3 (3 NOPs).
    options.Clear();
    options.mHasSackPermitted = true;
    options.mHasWindowScale   = true;
    options.mWindowScale      = 3;
    options.mSackBlockCount   = 1;
    options.mSackBlocks[0]    = {1000, 2000};
    VerifyEncodeDecodeRoundTrip(options, 16);
    memset(buffer, 0xaa, sizeof(buffer));
    SuccessOrQuit(options.Encode(buffer, sizeof(buffer), encodedLength));
    VerifyOrQuit(buffer[5] == TcpOptions::kOptionNop);
    VerifyOrQuit(buffer[6] == TcpOptions::kOptionSack);
    VerifyOrQuit(BigEndian::ReadUint32(&buffer[8]) == 1000u);
    VerifyOrQuit(BigEndian::ReadUint32(&buffer[12]) == 2000u);

    options.Clear();
    options.mHasWindowScale = true;
    options.mWindowScale    = 3;
    options.mSackBlockCount = 1;
    options.mSackBlocks[0]  = {3000, 4000};
    VerifyEncodeDecodeRoundTrip(options, 16);
    memset(buffer, 0xaa, sizeof(buffer));
    SuccessOrQuit(options.Encode(buffer, sizeof(buffer), encodedLength));
    VerifyOrQuit(buffer[3] == TcpOptions::kOptionNop);
    VerifyOrQuit(buffer[4] == TcpOptions::kOptionNop);
    VerifyOrQuit(buffer[5] == TcpOptions::kOptionNop);
    VerifyOrQuit(buffer[6] == TcpOptions::kOptionSack);
    VerifyOrQuit(BigEndian::ReadUint32(&buffer[8]) == 3000u);
    VerifyOrQuit(BigEndian::ReadUint32(&buffer[12]) == 4000u);
}

static void TestTcpOptionsWindowScaleClamping(void)
{
    static constexpr uint8_t kShifts[] = {0, 1, 14, 15, 16, 100, 255};

    TcpOptions options;
    TcpOptions parsed;
    uint8_t    buffer[TcpHeader::kMaxOptionsLength];
    uint16_t   encodedLength;

    printf("TestTcpOptionsWindowScaleClamping()\n");

    for (uint8_t shift : kShifts)
    {
        const uint8_t raw[]    = {TcpOptions::kOptionWindowScale, 3, shift, TcpOptions::kOptionEol};
        uint8_t       expected = (shift > TcpOptions::kMaxWindowScale) ? TcpOptions::kMaxWindowScale : shift;

        SuccessOrQuit(parsed.Parse(raw, sizeof(raw)));
        VerifyOrQuit(parsed.mHasWindowScale);
        VerifyOrQuit(parsed.mWindowScale == expected);

        options.Clear();
        options.mHasWindowScale = true;
        options.mWindowScale    = shift;
        SuccessOrQuit(options.Encode(buffer, sizeof(buffer), encodedLength));
        VerifyOrQuit(encodedLength == 4);
        VerifyOrQuit(buffer[2] == expected);
    }
}

static void TestTcpOptionsSackTruncation(void)
{
    uint8_t    fiveBlockRaw[2 + (5 * 8)];
    uint8_t    splitBlocksRaw[(2 + (2 * 8)) + (2 + (3 * 8))];
    TcpOptions parsed;
    uint16_t   offset;

    printf("TestTcpOptionsSackTruncation()\n");

    fiveBlockRaw[0] = TcpOptions::kOptionSack;
    fiveBlockRaw[1] = sizeof(fiveBlockRaw);
    for (uint8_t i = 0; i < 5; i++)
    {
        BigEndian::WriteUint32(100u + (i * 10u), &fiveBlockRaw[2 + (i * 8)]);
        BigEndian::WriteUint32(105u + (i * 10u), &fiveBlockRaw[2 + (i * 8) + 4]);
    }

    SuccessOrQuit(parsed.Parse(fiveBlockRaw, sizeof(fiveBlockRaw)));
    VerifyOrQuit(parsed.mSackBlockCount == TcpOptions::kMaxSackBlocks);
    for (uint8_t i = 0; i < TcpOptions::kMaxSackBlocks; i++)
    {
        VerifyOrQuit(parsed.mSackBlocks[i].mLeftEdge == 100u + (i * 10u));
        VerifyOrQuit(parsed.mSackBlocks[i].mRightEdge == 105u + (i * 10u));
    }

    offset                   = 0;
    splitBlocksRaw[offset++] = TcpOptions::kOptionSack;
    splitBlocksRaw[offset++] = 2 + (2 * 8);
    for (uint8_t i = 0; i < 2; i++)
    {
        BigEndian::WriteUint32(200u + (i * 10u), &splitBlocksRaw[offset]);
        offset = static_cast<uint16_t>(offset + 4);
        BigEndian::WriteUint32(205u + (i * 10u), &splitBlocksRaw[offset]);
        offset = static_cast<uint16_t>(offset + 4);
    }

    splitBlocksRaw[offset++] = TcpOptions::kOptionSack;
    splitBlocksRaw[offset++] = 2 + (3 * 8);
    for (uint8_t i = 2; i < 5; i++)
    {
        BigEndian::WriteUint32(200u + (i * 10u), &splitBlocksRaw[offset]);
        offset = static_cast<uint16_t>(offset + 4);
        BigEndian::WriteUint32(205u + (i * 10u), &splitBlocksRaw[offset]);
        offset = static_cast<uint16_t>(offset + 4);
    }

    SuccessOrQuit(parsed.Parse(splitBlocksRaw, sizeof(splitBlocksRaw)));
    VerifyOrQuit(parsed.mSackBlockCount == TcpOptions::kMaxSackBlocks);
    for (uint8_t i = 0; i < TcpOptions::kMaxSackBlocks; i++)
    {
        VerifyOrQuit(parsed.mSackBlocks[i].mLeftEdge == 200u + (i * 10u));
        VerifyOrQuit(parsed.mSackBlocks[i].mRightEdge == 205u + (i * 10u));
    }
}

static void TestTcpOptionsFastOpenValidation(void)
{
    static constexpr uint8_t kInvalidCookieLengths[] = {1, 2, 3, 5, 7, 9, 11, 13, 15, 17, 18, 20};

    TcpOptions options;
    TcpOptions parsed;
    uint8_t    raw[32];
    uint8_t    buffer[TcpHeader::kMaxOptionsLength];
    uint16_t   encodedLength;

    printf("TestTcpOptionsFastOpenValidation()\n");

    for (uint8_t cookieLen : kInvalidCookieLengths)
    {
        uint8_t optLen = static_cast<uint8_t>(2 + cookieLen);

        memset(raw, 0x5a, sizeof(raw));
        raw[0] = TcpOptions::kOptionFastOpen;
        raw[1] = optLen;

        VerifyOrQuit(parsed.Parse(raw, optLen) == kErrorParse);
        VerifyOrQuit(!parsed.mHasFastOpen);

        options.Clear();
        options.mHasFastOpen          = true;
        options.mFastOpenCookieLength = cookieLen;
        VerifyOrQuit(options.Encode(buffer, sizeof(buffer), encodedLength) == kErrorInvalidArgs);
        VerifyOrQuit(encodedLength == 0);
    }

    raw[0] = TcpOptions::kOptionFastOpen;
    raw[1] = 6;
    raw[2] = 0xde;
    raw[3] = 0xad;
    raw[4] = 0xbe;
    raw[5] = 0xef;
    raw[6] = TcpOptions::kOptionFastOpen;
    raw[7] = 2;
    SuccessOrQuit(parsed.Parse(raw, 8));
    VerifyOrQuit(parsed.mHasFastOpen);
    VerifyOrQuit(parsed.mFastOpenCookieLength == 0);
    VerifyOrQuit(parsed.mFastOpenCookie[0] == 0);
}

static void TestTcpOptionsDefensiveParsing(void)
{
    TcpOptions parsed;

    printf("TestTcpOptionsDefensiveParsing()\n");

    parsed.mHasMss           = true;
    parsed.mMss              = 1460;
    parsed.mHasWindowScale   = true;
    parsed.mWindowScale      = 5;
    parsed.mHasSackPermitted = true;
    parsed.mHasTimestamps    = true;
    parsed.mTsVal            = 42;
    parsed.mTsEcr            = 24;
    parsed.mSackBlockCount   = 1;
    parsed.mHasFastOpen      = true;

    {
        const uint8_t onlyMss[] = {TcpOptions::kOptionMss, 4, 0x01, 0xda};

        SuccessOrQuit(parsed.Parse(onlyMss, sizeof(onlyMss)));
        VerifyOrQuit(parsed.mHasMss && (parsed.mMss == 474));
        VerifyOrQuit(!parsed.mHasWindowScale);
        VerifyOrQuit(!parsed.mHasSackPermitted);
        VerifyOrQuit(!parsed.mHasTimestamps);
        VerifyOrQuit(parsed.mSackBlockCount == 0);
        VerifyOrQuit(!parsed.mHasFastOpen);
    }

    {
        const uint8_t eolEarlyStop[] = {
            TcpOptions::kOptionMss,         4, 0x04, 0xc4, TcpOptions::kOptionEol, TcpOptions::kOptionMss, 0,
            TcpOptions::kOptionWindowScale, 3, 7,
        };

        SuccessOrQuit(parsed.Parse(eolEarlyStop, sizeof(eolEarlyStop)));
        VerifyOrQuit(parsed.mHasMss && (parsed.mMss == 1220));
        VerifyOrQuit(!parsed.mHasWindowScale);
    }

    {
        const uint8_t singleEol[] = {TcpOptions::kOptionEol};
        const uint8_t nopsOnly[]  = {TcpOptions::kOptionNop, TcpOptions::kOptionNop, TcpOptions::kOptionNop,
                                     TcpOptions::kOptionNop};

        SuccessOrQuit(parsed.Parse(singleEol, sizeof(singleEol)));
        VerifyOrQuit(!parsed.mHasMss);
        SuccessOrQuit(parsed.Parse(nopsOnly, sizeof(nopsOnly)));
        VerifyOrQuit(!parsed.mHasMss);
    }

    {
        const uint8_t withUnknown[] = {
            TcpOptions::kOptionNop,
            253,
            2,
            TcpOptions::kOptionMss,
            4,
            0x02,
            0x00,
            254,
            6,
            0xaa,
            0xbb,
            0xcc,
            0xdd,
            TcpOptions::kOptionSackPermitted,
            2,
            TcpOptions::kOptionEol,
        };

        SuccessOrQuit(parsed.Parse(withUnknown, sizeof(withUnknown)));
        VerifyOrQuit(parsed.mHasMss && (parsed.mMss == 512));
        VerifyOrQuit(parsed.mHasSackPermitted);
    }

    VerifyOrQuit(parsed.Parse(nullptr, 4) == kErrorParse);

    {
        const uint8_t truncatedKind[] = {TcpOptions::kOptionMss};

        VerifyOrQuit(parsed.Parse(truncatedKind, sizeof(truncatedKind)) == kErrorParse);
    }

    {
        const uint8_t knownLen0[]   = {TcpOptions::kOptionMss, 0, 0x01, 0x02};
        const uint8_t knownLen1[]   = {TcpOptions::kOptionMss, 1, 0x01, 0x02};
        const uint8_t unknownLen0[] = {99, 0, 0x01, 0x02};
        const uint8_t unknownLen1[] = {99, 1, 0x01, 0x02};

        VerifyOrQuit(parsed.Parse(knownLen0, sizeof(knownLen0)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(knownLen1, sizeof(knownLen1)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(unknownLen0, sizeof(unknownLen0)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(unknownLen1, sizeof(unknownLen1)) == kErrorParse);
    }

    {
        const uint8_t mssOverrun[]     = {TcpOptions::kOptionMss, 4, 0x05};
        const uint8_t unknownOverrun[] = {99, 10, 0x01, 0x02};

        VerifyOrQuit(parsed.Parse(mssOverrun, sizeof(mssOverrun)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(unknownOverrun, sizeof(unknownOverrun)) == kErrorParse);
    }

    {
        const uint8_t badMssLen2[]    = {TcpOptions::kOptionMss, 2};
        const uint8_t badMssLen3[]    = {TcpOptions::kOptionMss, 3, 0x01};
        const uint8_t badMssLen5[]    = {TcpOptions::kOptionMss, 5, 0x01, 0x02, 0x03};
        const uint8_t badWscaleLen2[] = {TcpOptions::kOptionWindowScale, 2};
        const uint8_t badWscaleLen4[] = {TcpOptions::kOptionWindowScale, 4, 0x01, 0x02};
        const uint8_t badSackPerm[]   = {TcpOptions::kOptionSackPermitted, 3, 0x00};
        const uint8_t badTsLen9[]     = {TcpOptions::kOptionTimestamps, 9, 0, 0, 0, 0, 0, 0, 0};
        const uint8_t badTsLen11[]    = {TcpOptions::kOptionTimestamps, 11, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        const uint8_t badSackEmpty[]  = {TcpOptions::kOptionSack, 2};
        const uint8_t badSackShort[]  = {TcpOptions::kOptionSack, 6, 0, 0, 0, 0};
        const uint8_t badSackOdd[]    = {TcpOptions::kOptionSack, 14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

        VerifyOrQuit(parsed.Parse(badMssLen2, sizeof(badMssLen2)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(badMssLen3, sizeof(badMssLen3)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(badMssLen5, sizeof(badMssLen5)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(badWscaleLen2, sizeof(badWscaleLen2)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(badWscaleLen4, sizeof(badWscaleLen4)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(badSackPerm, sizeof(badSackPerm)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(badTsLen9, sizeof(badTsLen9)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(badTsLen11, sizeof(badTsLen11)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(badSackEmpty, sizeof(badSackEmpty)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(badSackShort, sizeof(badSackShort)) == kErrorParse);
        VerifyOrQuit(parsed.Parse(badSackOdd, sizeof(badSackOdd)) == kErrorParse);
    }

    {
        const uint8_t validThenBad[] = {TcpOptions::kOptionMss, 4, 0x04, 0x00, 99, 0};

        VerifyOrQuit(parsed.Parse(validThenBad, sizeof(validThenBad)) == kErrorParse);
        VerifyOrQuit(!parsed.mHasMss);
        VerifyOrQuit(parsed.mMss == 0);
    }
}

static void TestTcpOptionsEncodeErrors(void)
{
    TcpOptions options;
    uint8_t    largeBuffer[64];
    uint16_t   encodedLength;

    printf("TestTcpOptionsEncodeErrors()\n");

    options.Clear();
    options.mHasTimestamps  = true;
    options.mSackBlockCount = TcpOptions::kMaxSackBlocks;
    VerifyOrQuit(options.GetEncodedLength() == 48);
    VerifyOrQuit(options.Encode(largeBuffer, sizeof(largeBuffer), encodedLength) == kErrorNoBufs);
    VerifyOrQuit(encodedLength == 0);

    memset(largeBuffer, 0xcc, sizeof(largeBuffer));
    options.Clear();
    options.mHasTimestamps = true;
    VerifyOrQuit(options.GetEncodedLength() == 12);
    VerifyOrQuit(options.Encode(largeBuffer, 11, encodedLength) == kErrorNoBufs);
    VerifyOrQuit(encodedLength == 0);
    VerifyOrQuit(largeBuffer[0] == 0xcc);
    VerifyOrQuit(options.Encode(largeBuffer, 0, encodedLength) == kErrorNoBufs);
    VerifyOrQuit(encodedLength == 0);

    VerifyOrQuit(options.Encode(nullptr, TcpHeader::kMaxOptionsLength, encodedLength) == kErrorInvalidArgs);
    VerifyOrQuit(encodedLength == 0);
    VerifyOrQuit(options.Encode(nullptr, 0, encodedLength) == kErrorInvalidArgs);
    VerifyOrQuit(encodedLength == 0);

    options.Clear();
    options.mSackBlockCount = TcpOptions::kMaxSackBlocks + 1;
    VerifyOrQuit(options.Encode(largeBuffer, sizeof(largeBuffer), encodedLength) == kErrorInvalidArgs);
    VerifyOrQuit(encodedLength == 0);
}

static void TestTcpOptionsMessageRoundTrip(void)
{
    static const uint8_t kPayload[] = {'h', 'e', 'l', 'l', 'o'};

    Instance         *instance = testInitInstance();
    OwnedPtr<Message> message;
    TcpHeader         header;
    TcpOptions        options;
    TcpOptions        parsed;
    uint16_t          optionsLen;

    printf("TestTcpOptionsMessageRoundTrip()\n");

    VerifyOrQuit(instance != nullptr);
    SuccessOrQuit(instance->Get<MessagePool>().Allocate(Message::kTypeIp6, message));
    VerifyOrQuit(message != nullptr);

    options.Clear();
    options.mHasMss           = true;
    options.mMss              = TcpOptions::kThreadDefaultMss;
    options.mHasWindowScale   = true;
    options.mWindowScale      = 4;
    options.mHasSackPermitted = true;
    options.mHasTimestamps    = true;
    options.mTsVal            = 0x12345678;
    options.mTsEcr            = 0x9abcdef0;
    optionsLen                = options.GetEncodedLength();
    VerifyOrQuit(optionsLen == 20);

    header.Clear();
    header.SetSourcePort(12345);
    header.SetDestinationPort(80);
    header.SetHeaderLength(static_cast<uint8_t>(TcpHeader::kMinHeaderLength + optionsLen));
    header.SetControlFlags(TcpHeader::kFlagSyn);

    SuccessOrQuit(message->Append(header));
    SuccessOrQuit(options.EncodeTo(*message));
    SuccessOrQuit(message->AppendBytes(kPayload, sizeof(kPayload)));
    VerifyOrQuit(message->GetLength() == TcpHeader::kMinHeaderLength + optionsLen + sizeof(kPayload));

    SuccessOrQuit(parsed.ParseFrom(*message, TcpHeader::kMinHeaderLength, optionsLen));
    VerifyOptionsEqual(options, parsed);

    SuccessOrQuit(parsed.ParseFrom(*message, TcpHeader::kMinHeaderLength, 0));
    VerifyOrQuit(!parsed.mHasMss);
    VerifyOrQuit(!parsed.mHasTimestamps);

    SuccessOrQuit(parsed.ParseFrom(*message, message->GetLength(), 0));
    VerifyOrQuit(parsed.ParseFrom(*message, static_cast<uint16_t>(message->GetLength() + 1), 0) == kErrorParse);
    VerifyOrQuit(parsed.ParseFrom(*message, 0xffff, 4) == kErrorParse);

    parsed.mHasMss = true;
    VerifyOrQuit(message->GetLength() >= TcpHeader::kMaxOptionsLength + 1);
    VerifyOrQuit(parsed.ParseFrom(*message, 0, TcpHeader::kMaxOptionsLength + 1) == kErrorParse);
    VerifyOrQuit(!parsed.mHasMss);

    parsed.mHasMss = true;
    VerifyOrQuit(parsed.ParseFrom(*message, static_cast<uint16_t>(message->GetLength() - 2), 4) == kErrorParse);
    VerifyOrQuit(!parsed.mHasMss);

    options.Clear();
    {
        uint16_t lenBefore = message->GetLength();

        SuccessOrQuit(options.EncodeTo(*message));
        VerifyOrQuit(message->GetLength() == lenBefore);
    }

    options.mHasTimestamps  = true;
    options.mSackBlockCount = TcpOptions::kMaxSackBlocks;
    {
        uint16_t lenBefore = message->GetLength();

        VerifyOrQuit(options.EncodeTo(*message) == kErrorNoBufs);
        VerifyOrQuit(message->GetLength() == lenBefore);
    }

    options.Clear();
    options.mSackBlockCount = TcpOptions::kMaxSackBlocks + 1;
    {
        uint16_t lenBefore = message->GetLength();

        VerifyOrQuit(options.EncodeTo(*message) == kErrorInvalidArgs);
        VerifyOrQuit(message->GetLength() == lenBefore);
    }

    {
        const uint8_t malformed[] = {TcpOptions::kOptionMss, 0, 0x00, 0x00};
        uint16_t      offset      = message->GetLength();

        SuccessOrQuit(message->AppendBytes(malformed, sizeof(malformed)));
        VerifyOrQuit(parsed.ParseFrom(*message, offset, sizeof(malformed)) == kErrorParse);
        VerifyOrQuit(!parsed.mHasMss);
    }

    message.Free();
    testFreeInstance(instance);
}

static void TestComputeEffectiveMss(void)
{
    printf("TestComputeEffectiveMss()\n");

    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1440, 1280, 0) == TcpOptions::kThreadDefaultMss);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1440, 1280, 12) == TcpOptions::kThreadDefaultMss - 12);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1440, 1280, 40) == TcpOptions::kThreadDefaultMss - 40);

    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1440, 1280, 0, TcpOptions::kDefaultIp6Mss) ==
                 TcpOptions::kDefaultIp6Mss);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 1280, 12, TcpOptions::kDefaultIp6Mss) == 1208);

    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(256, 1280, 12) == 244);

    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 300, 12) == 228);

    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(0, 1280, 40) == TcpOptions::kMinMss - TcpHeader::kMaxOptionsLength);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1, 1280, 40) == 24);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(63, 1280, 40) == 24);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(64, 1280, 40) == 24);

    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 0, 40) == 24);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 59, 40) == 24);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 60, 40) == 24);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 61, 40) == 24);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 100, 40) == 24);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 123, 40) == 24);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 124, 40) == 24);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 125, 40) == 25);

    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(0, 0, 100) == 24);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(0, 0, 65535) == 24);

    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 1280, 0, 0) == TcpOptions::kMinMss);
    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(1220, 1280, 40, 20) == 24);

    VerifyOrQuit(TcpOptions::ComputeEffectiveMss(65535, 65535, 0, 65535) == 65535 - 60);
}

#endif // OPENTHREAD_CONFIG_TCP_ENABLE

} // namespace Ip6
} // namespace ot

int main(void)
{
    ot::Ip6::TestTcpHeader();
#if OPENTHREAD_CONFIG_TCP_ENABLE
    ot::Ip6::TestTcpOptionsRoundTrip();
    ot::Ip6::TestTcpOptionsWindowScaleClamping();
    ot::Ip6::TestTcpOptionsSackTruncation();
    ot::Ip6::TestTcpOptionsFastOpenValidation();
    ot::Ip6::TestTcpOptionsDefensiveParsing();
    ot::Ip6::TestTcpOptionsEncodeErrors();
    ot::Ip6::TestTcpOptionsMessageRoundTrip();
    ot::Ip6::TestComputeEffectiveMss();
#endif
    printf("All tests passed\n");
    return 0;
}
