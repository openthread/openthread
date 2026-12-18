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
 *   This file implements framing Spinel frames on a byte stream.
 */

#include "openthread-posix-config.h"

#include "net_rcp_framing.hpp"

#if OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE || OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE

#include <string.h>

#include "common/code_utils.hpp"
#include "common/encoding.hpp"

namespace ot {
namespace Posix {
namespace NetRcp {

otError EncodeFramePrefix(uint16_t aLength, uint8_t *aPrefix)
{
    otError error = OT_ERROR_NONE;

    VerifyOrExit((aLength > 0) && (aLength <= kMaxFrameLength), error = OT_ERROR_INVALID_ARGS);
    BigEndian::WriteUint16(aLength, aPrefix);

exit:
    return error;
}

otError FrameReassembler::Feed(const uint8_t *aData, size_t aLength, FrameHandler aHandler, void *aContext)
{
    otError error = OT_ERROR_NONE;

    while (aLength > 0)
    {
        size_t want = kLengthFieldSize;
        size_t take;

        if (mFill >= kLengthFieldSize)
        {
            want += BigEndian::ReadUint16(mBuffer);
        }

        take = want - mFill;

        if (take > aLength)
        {
            take = aLength;
        }

        memcpy(&mBuffer[mFill], aData, take);
        mFill += static_cast<uint16_t>(take);
        aData += take;
        aLength -= take;

        if (mFill == kLengthFieldSize)
        {
            uint16_t length = BigEndian::ReadUint16(mBuffer);

            VerifyOrExit((length > 0) && (length <= kMaxFrameLength), error = OT_ERROR_PARSE);
        }
        else if (mFill > kLengthFieldSize && mFill == kLengthFieldSize + BigEndian::ReadUint16(mBuffer))
        {
            uint16_t length = mFill - kLengthFieldSize;

            mFill = 0;
            aHandler(aContext, &mBuffer[kLengthFieldSize], length);
        }
    }

exit:
    return error;
}

} // namespace NetRcp
} // namespace Posix
} // namespace ot

#endif // OPENTHREAD_POSIX_CONFIG_SPINEL_SHIM_INTERFACE_ENABLE || OPENTHREAD_POSIX_CONFIG_SPINEL_QUIC_INTERFACE_ENABLE
