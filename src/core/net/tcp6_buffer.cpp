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
 *   This file implements `MessagePool`-native TCP transmit stream buffering.
 */

#include "tcp6_buffer.hpp"

#if OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE

#include "instance/instance.hpp"

namespace ot {
namespace Ip6 {

//---------------------------------------------------------------------------------------------------------------------
// TcpSendBuffer

void TcpSendBuffer::Init(uint16_t aMaxBytes)
{
    mMessage.Free();
    mMaxBytes = Min(aMaxBytes, kMaxCapacity);
}

void TcpSendBuffer::Free(void)
{
    mMessage.Free();
    mMaxBytes = 0;
}

Error TcpSendBuffer::AppendMessage(OwnedPtr<Message> &aMessage)
{
    Error    error = kErrorNone;
    uint16_t length;

    VerifyOrExit(aMessage != nullptr, error = kErrorInvalidArgs);

    length = aMessage->GetLength();

    if (length == 0)
    {
        aMessage.Free();
        ExitNow();
    }

    VerifyOrExit(length <= GetFreeBytes(), error = kErrorNoBufs);

    if ((mMessage == nullptr) && (aMessage->GetType() == Message::kTypeTcp) &&
        (aMessage->GetReserved() < Message::kBufferDataSize))
    {
        mMessage = aMessage.PassOwnership();
        mMessage->SetOffset(0);
        ExitNow();
    }

    if (mMessage == nullptr)
    {
        OwnedPtr<Message> tcpMsg;

        SuccessOrExit(error = aMessage->Get<MessagePool>().Allocate(Message::kTypeTcp, tcpMsg));
        SuccessOrExit(error = tcpMsg->AppendBytesFromMessage(*aMessage, 0, length));
        mMessage = tcpMsg.PassOwnership();
    }
    else
    {
        uint16_t oldLen = mMessage->GetLength();

        error = mMessage->AppendBytesFromMessage(*aMessage, 0, length);

        if (error != kErrorNone)
        {
            IgnoreError(mMessage->SetLength(oldLen));
            ExitNow();
        }
    }

    aMessage.Free();

exit:
    return error;
}

Error TcpSendBuffer::AppendBytes(Instance &aInstance, const uint8_t *aData, uint16_t aLength, uint16_t &aWritten)
{
    Error        error = kErrorNone;
    MessagePool &pool  = aInstance.Get<MessagePool>();
    uint16_t     toWrite;
    uint16_t     availBufs;
    uint32_t     maxFitBytes;
    uint16_t     chunkLen;
    uint16_t     oldLen = GetQueuedBytes();
    bool         isNew  = (mMessage == nullptr);

    aWritten = 0;

    VerifyOrExit(aLength > 0);
    VerifyOrExit(aData != nullptr, error = kErrorInvalidArgs);

    toWrite = Min(aLength, GetFreeBytes());
    VerifyOrExit(toWrite > 0, error = kErrorNoBufs);

    availBufs = pool.GetAvailableTcpBufferCount();

    if (isNew)
    {
        VerifyOrExit(availBufs > 0, error = kErrorNoBufs);
        maxFitBytes = Message::kHeadBufferDataSize + static_cast<uint32_t>(availBufs - 1) * Message::kBufferDataSize;
    }
    else
    {
        maxFitBytes =
            mMessage->GetFreeSpaceInLastBuffer() + static_cast<uint32_t>(availBufs) * Message::kBufferDataSize;
    }

    chunkLen = static_cast<uint16_t>(Min<uint32_t>(toWrite, maxFitBytes));
    VerifyOrExit(chunkLen > 0, error = kErrorNoBufs);

    if (isNew)
    {
        SuccessOrExit(error = pool.Allocate(Message::kTypeTcp, mMessage));
    }

    error = mMessage->AppendBytes(aData, chunkLen);

    if (error != kErrorNone)
    {
        if (isNew)
        {
            mMessage.Free();
        }
        else
        {
            IgnoreError(mMessage->SetLength(oldLen));
        }

        ExitNow();
    }

    aWritten = chunkLen;

exit:
    return error;
}

Error TcpSendBuffer::Read(uint16_t aOffset, uint8_t *aBuffer, uint16_t aLength) const
{
    Error    error  = kErrorNone;
    uint16_t queued = GetQueuedBytes();

    VerifyOrExit(aOffset <= queued, error = kErrorInvalidArgs);
    VerifyOrExit(aLength <= queued - aOffset, error = kErrorInvalidArgs);
    VerifyOrExit(aLength > 0);
    VerifyOrExit(aBuffer != nullptr, error = kErrorInvalidArgs);

    IgnoreError(mMessage->Read(aOffset, aBuffer, aLength));

exit:
    return error;
}

Error TcpSendBuffer::CopyTo(uint16_t aOffset, uint16_t aLength, Message &aDest) const
{
    Error    error  = kErrorNone;
    uint16_t queued = GetQueuedBytes();
    uint16_t origDestLen;

    VerifyOrExit(aOffset <= queued, error = kErrorInvalidArgs);
    VerifyOrExit(aLength <= queued - aOffset, error = kErrorInvalidArgs);
    VerifyOrExit(aLength > 0);

    origDestLen = aDest.GetLength();
    error       = aDest.AppendBytesFromMessage(*mMessage, aOffset, aLength);

    if (error != kErrorNone)
    {
        IgnoreError(aDest.SetLength(origDestLen));
    }

exit:
    return error;
}

void TcpSendBuffer::AdvanceUna(uint16_t aAckedBytes)
{
    uint16_t queued = GetQueuedBytes();
    uint16_t step   = Min(aAckedBytes, queued);

    VerifyOrExit(step > 0);

    if (step >= queued)
    {
        mMessage.Free();
    }
    else
    {
        mMessage->RemoveHeader(step);
    }

exit:
    return;
}

} // namespace Ip6
} // namespace ot

#endif // OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
