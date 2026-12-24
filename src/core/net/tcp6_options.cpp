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
 *   This file implements TCP option parsing, encoding, and MSS calculation.
 */

#include "tcp6_options.hpp"

#if OPENTHREAD_CONFIG_TCP_ENABLE

#include <string.h>

#include "common/code_utils.hpp"
#include "common/encoding.hpp"
#include "common/num_utils.hpp"

namespace ot {
namespace Ip6 {

bool TcpOptions::IsValidFastOpenCookieLength(uint8_t aLength)
{
    return (aLength == 0) || (IsValueInRange<uint8_t>(aLength, kMinFastOpenCookieLength, kMaxFastOpenCookieLength) &&
                              ((aLength % 2) == 0));
}

uint8_t TcpOptions::AlignFor32BitPayload(uint16_t aOffset)
{
    // Pad with NOPs so the 2-byte option header lands at (offset % 4) == 2,
    // aligning following 32-bit fields (TSval/TSecr, SACK edges) on 4-byte boundaries.
    return static_cast<uint8_t>((kOptionHeaderLength + kOptionWordSize - (aOffset % kOptionWordSize)) %
                                kOptionWordSize);
}

Error TcpOptions::Parse(const uint8_t *aBytes, uint16_t aLength)
{
    Error    error  = kErrorNone;
    uint16_t offset = 0;

    Clear();

    VerifyOrExit(aLength > 0);
    VerifyOrExit(aBytes != nullptr, error = kErrorParse);

    while (offset < aLength)
    {
        uint8_t  kind = aBytes[offset];
        uint16_t remaining;
        uint8_t  optLen;

        if (kind == kOptionEol)
        {
            break;
        }

        if (kind == kOptionNop)
        {
            offset++;
            continue;
        }

        remaining = static_cast<uint16_t>(aLength - offset);
        VerifyOrExit(remaining >= kOptionHeaderLength, error = kErrorParse);

        optLen = aBytes[offset + 1];
        VerifyOrExit((optLen >= kOptionHeaderLength) && (optLen <= remaining), error = kErrorParse);

        switch (kind)
        {
        case kOptionMss:
            VerifyOrExit(optLen == kMssOptionLength, error = kErrorParse);
            mHasMss = true;
            mMss    = BigEndian::ReadUint16(&aBytes[offset + kOptionHeaderLength]);
            break;

        case kOptionWindowScale:
            VerifyOrExit(optLen == kWindowScaleOptionLength, error = kErrorParse);
            mHasWindowScale = true;
            mWindowScale    = Min<uint8_t>(aBytes[offset + kOptionHeaderLength], kMaxWindowScale);
            break;

        case kOptionSackPermitted:
            VerifyOrExit(optLen == kSackPermittedOptionLength, error = kErrorParse);
            mHasSackPermitted = true;
            break;

        case kOptionSack:
            VerifyOrExit((optLen >= kOptionHeaderLength + kSackBlockLength) &&
                             (((optLen - kOptionHeaderLength) % kSackBlockLength) == 0),
                         error = kErrorParse);

            for (uint16_t pos = kOptionHeaderLength; pos < optLen; pos = static_cast<uint16_t>(pos + kSackBlockLength))
            {
                if (mSackBlockCount < kMaxSackBlocks)
                {
                    mSackBlocks[mSackBlockCount].mLeftEdge = BigEndian::ReadUint32(&aBytes[offset + pos]);
                    mSackBlocks[mSackBlockCount].mRightEdge =
                        BigEndian::ReadUint32(&aBytes[offset + pos + sizeof(uint32_t)]);
                    mSackBlockCount++;
                }
            }
            break;

        case kOptionTimestamps:
            VerifyOrExit(optLen == kTimestampsOptionLength, error = kErrorParse);
            mHasTimestamps = true;
            mTsVal         = BigEndian::ReadUint32(&aBytes[offset + kOptionHeaderLength]);
            mTsEcr         = BigEndian::ReadUint32(&aBytes[offset + kOptionHeaderLength + sizeof(uint32_t)]);
            break;

        case kOptionFastOpen:
        {
            uint8_t cookieLength = static_cast<uint8_t>(optLen - kOptionHeaderLength);

            VerifyOrExit(IsValidFastOpenCookieLength(cookieLength), error = kErrorParse);
            mHasFastOpen          = true;
            mFastOpenCookieLength = cookieLength;
            ClearAllBytes(mFastOpenCookie);

            if (cookieLength > 0)
            {
                memcpy(mFastOpenCookie, &aBytes[offset + kOptionHeaderLength], cookieLength);
            }
            break;
        }

        default:
            break;
        }

        offset = static_cast<uint16_t>(offset + optLen);
    }

exit:
    if (error != kErrorNone)
    {
        Clear();
    }

    return error;
}

Error TcpOptions::ParseFrom(const Message &aMessage, uint16_t aOffset, uint16_t aLength)
{
    Error   error = kErrorNone;
    uint8_t buffer[TcpHeader::kMaxOptionsLength];

    Clear();

    VerifyOrExit(aLength <= sizeof(buffer), error = kErrorParse);
    SuccessOrExit(error = aMessage.Read(aOffset, buffer, aLength));

    error = Parse(buffer, aLength);

exit:
    return error;
}

uint16_t TcpOptions::GetEncodedLength(void) const
{
    uint16_t length = 0;

    if (mHasMss)
    {
        length = static_cast<uint16_t>(length + kMssOptionLength);
    }

    if (mHasSackPermitted)
    {
        length = static_cast<uint16_t>(length + kSackPermittedOptionLength);
    }

    if (mHasTimestamps)
    {
        length = static_cast<uint16_t>(length + AlignFor32BitPayload(length) + kTimestampsOptionLength);
    }

    if (mHasWindowScale)
    {
        length = static_cast<uint16_t>(length + kWindowScaleOptionLength);
    }

    if (mSackBlockCount > 0)
    {
        uint8_t blockCount = Min<uint8_t>(mSackBlockCount, kMaxSackBlocks);

        length = static_cast<uint16_t>(length + AlignFor32BitPayload(length) + kOptionHeaderLength +
                                       (blockCount * kSackBlockLength));
    }

    if (mHasFastOpen)
    {
        uint8_t cookieLength = Min<uint8_t>(mFastOpenCookieLength, kMaxFastOpenCookieLength);

        length = static_cast<uint16_t>(length + kOptionHeaderLength + cookieLength);
    }

    if ((length % kOptionWordSize) != 0)
    {
        length = static_cast<uint16_t>(length + kOptionWordSize - (length % kOptionWordSize));
    }

    return length;
}

Error TcpOptions::Encode(uint8_t *aBuffer, uint16_t aMaxLength, uint16_t &aEncodedLength) const
{
    Error    error  = kErrorNone;
    uint16_t offset = 0;
    uint16_t encodedLength;
    uint16_t maxAllowedLength;

    aEncodedLength = 0;

    VerifyOrExit(mSackBlockCount <= kMaxSackBlocks, error = kErrorInvalidArgs);
    VerifyOrExit(!mHasFastOpen || IsValidFastOpenCookieLength(mFastOpenCookieLength), error = kErrorInvalidArgs);

    encodedLength = GetEncodedLength();
    VerifyOrExit(encodedLength > 0);

    VerifyOrExit(aBuffer != nullptr, error = kErrorInvalidArgs);

    maxAllowedLength = Min<uint16_t>(aMaxLength, TcpHeader::kMaxOptionsLength);
    VerifyOrExit(encodedLength <= maxAllowedLength, error = kErrorNoBufs);

    if (mHasMss)
    {
        aBuffer[offset++] = kOptionMss;
        aBuffer[offset++] = kMssOptionLength;
        BigEndian::WriteUint16(mMss, &aBuffer[offset]);
        offset = static_cast<uint16_t>(offset + sizeof(uint16_t));
    }

    if (mHasSackPermitted)
    {
        aBuffer[offset++] = kOptionSackPermitted;
        aBuffer[offset++] = kSackPermittedOptionLength;
    }

    if (mHasTimestamps)
    {
        uint8_t nopCount = AlignFor32BitPayload(offset);

        for (uint8_t i = 0; i < nopCount; i++)
        {
            aBuffer[offset++] = kOptionNop;
        }

        aBuffer[offset++] = kOptionTimestamps;
        aBuffer[offset++] = kTimestampsOptionLength;
        BigEndian::WriteUint32(mTsVal, &aBuffer[offset]);
        offset = static_cast<uint16_t>(offset + sizeof(uint32_t));
        BigEndian::WriteUint32(mTsEcr, &aBuffer[offset]);
        offset = static_cast<uint16_t>(offset + sizeof(uint32_t));
    }

    if (mHasWindowScale)
    {
        aBuffer[offset++] = kOptionWindowScale;
        aBuffer[offset++] = kWindowScaleOptionLength;
        aBuffer[offset++] = Min<uint8_t>(mWindowScale, kMaxWindowScale);
    }

    if (mSackBlockCount > 0)
    {
        uint8_t nopCount = AlignFor32BitPayload(offset);

        for (uint8_t i = 0; i < nopCount; i++)
        {
            aBuffer[offset++] = kOptionNop;
        }

        aBuffer[offset++] = kOptionSack;
        aBuffer[offset++] = static_cast<uint8_t>(kOptionHeaderLength + (mSackBlockCount * kSackBlockLength));

        for (uint8_t i = 0; i < mSackBlockCount; i++)
        {
            BigEndian::WriteUint32(mSackBlocks[i].mLeftEdge, &aBuffer[offset]);
            offset = static_cast<uint16_t>(offset + sizeof(uint32_t));
            BigEndian::WriteUint32(mSackBlocks[i].mRightEdge, &aBuffer[offset]);
            offset = static_cast<uint16_t>(offset + sizeof(uint32_t));
        }
    }

    if (mHasFastOpen)
    {
        aBuffer[offset++] = kOptionFastOpen;
        aBuffer[offset++] = static_cast<uint8_t>(kOptionHeaderLength + mFastOpenCookieLength);

        if (mFastOpenCookieLength > 0)
        {
            memcpy(&aBuffer[offset], mFastOpenCookie, mFastOpenCookieLength);
            offset = static_cast<uint16_t>(offset + mFastOpenCookieLength);
        }
    }

    while ((offset % kOptionWordSize) != 0)
    {
        aBuffer[offset++] = kOptionEol;
    }

    aEncodedLength = offset;

exit:
    return error;
}

Error TcpOptions::EncodeTo(Message &aMessage) const
{
    Error    error = kErrorNone;
    uint8_t  buffer[TcpHeader::kMaxOptionsLength];
    uint16_t length;

    SuccessOrExit(error = Encode(buffer, sizeof(buffer), length));

    if (length > 0)
    {
        error = aMessage.AppendBytes(buffer, length);
    }

exit:
    return error;
}

uint16_t TcpOptions::ComputeEffectiveMss(uint16_t aPeerMss,
                                         uint16_t aLocalMtu,
                                         uint16_t aOptionsLength,
                                         uint16_t aMaxMss)
{
    static constexpr uint16_t kFixedHeadersLength = sizeof(Header) + TcpHeader::kMinHeaderLength;

    uint16_t maxMss        = Max<uint16_t>(aMaxMss, kMinMss);
    uint16_t peerMss       = Clamp<uint16_t>(aPeerMss, kMinMss, maxMss);
    uint16_t localMss      = (aLocalMtu > kFixedHeadersLength)
                                 ? Max<uint16_t>(static_cast<uint16_t>(aLocalMtu - kFixedHeadersLength), kMinMss)
                                 : kMinMss;
    uint16_t optionsLength = Min<uint16_t>(aOptionsLength, TcpHeader::kMaxOptionsLength);
    uint16_t baseMss       = Min<uint16_t>(peerMss, localMss);

    return static_cast<uint16_t>(baseMss - optionsLength);
}

} // namespace Ip6
} // namespace ot

#endif // OPENTHREAD_CONFIG_TCP_ENABLE
