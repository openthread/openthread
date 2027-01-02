/*
 *  Copyright (c) 2016, The OpenThread Authors.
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

#include "common/appender.hpp"
#include "common/debug.hpp"
#include "common/message.hpp"
#include "common/owned_ptr.hpp"
#include "common/random.hpp"
#include "instance/instance.hpp"

#include "test_platform.h"
#include "test_util.hpp"

namespace ot {

void TestMessage(uint16_t aReservedLength)
{
    static constexpr uint16_t kMaxSize    = (Buffer::kSize * 3 + 24);
    static constexpr uint16_t kOffsetStep = 101;
    static constexpr uint16_t kLengthStep = 21;

    Instance         *instance;
    MessagePool      *messagePool;
    OwnedPtr<Message> message;
    OwnedPtr<Message> message2;
    uint8_t           writeBuffer[kMaxSize];
    uint8_t           readBuffer[kMaxSize];
    uint8_t           zeroBuffer[kMaxSize];

    printf("TestMessage(aReservedLength: %u)\n", aReservedLength);

    memset(zeroBuffer, 0, sizeof(zeroBuffer));

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    messagePool = &instance->Get<MessagePool>();

    Random::NonCrypto::FillBuffer(writeBuffer, kMaxSize);

    SuccessOrQuit(messagePool->Allocate(Message::kTypeIp6, aReservedLength, message));
    message->SetLinkSecurityEnabled(kWithLinkSecurity);
    SuccessOrQuit(message->SetPriority(Message::Priority::kPriorityNet));
    message->SetType(Message::Type::kType6lowpan);
    message->SetSubType(Message::SubType::kSubTypeJoinerEntrust);
    message->SetLoopbackToHostAllowed(true);
    message->SetOrigin(Message::kOriginHostUntrusted);
    SuccessOrQuit(message->SetLength(kMaxSize));
    message->WriteBytes(0, writeBuffer, kMaxSize);
    SuccessOrQuit(message->Read(0, readBuffer, kMaxSize));
    VerifyOrQuit(memcmp(writeBuffer, readBuffer, kMaxSize) == 0);
    VerifyOrQuit(message->CompareBytes(0, readBuffer, kMaxSize));
    VerifyOrQuit(message->Compare(0, readBuffer));
    VerifyOrQuit(message->GetLength() == kMaxSize);

    message->SetOffset(0);

    for (uint16_t offset = 0; offset < kMaxSize; offset++)
    {
        for (uint16_t length = 0; length <= kMaxSize - offset; length++)
        {
            for (uint16_t i = 0; i < length; i++)
            {
                writeBuffer[offset + i]++;
            }

            message->WriteBytes(offset, &writeBuffer[offset], length);

            SuccessOrQuit(message->Read(0, readBuffer, kMaxSize));
            VerifyOrQuit(memcmp(writeBuffer, readBuffer, kMaxSize) == 0);
            VerifyOrQuit(message->Compare(0, writeBuffer));

            memset(readBuffer, 0, sizeof(readBuffer));
            SuccessOrQuit(message->Read(offset, readBuffer, length));
            VerifyOrQuit(memcmp(readBuffer, &writeBuffer[offset], length) == 0);
            VerifyOrQuit(memcmp(&readBuffer[length], zeroBuffer, kMaxSize - length) == 0, "read after length");

            VerifyOrQuit(message->CompareBytes(offset, &writeBuffer[offset], length));

            if (length == 0)
            {
                continue;
            }

            // Change the first byte, and then last byte, and verify that
            // `CompareBytes()` correctly fails.

            writeBuffer[offset]++;
            VerifyOrQuit(!message->CompareBytes(offset, &writeBuffer[offset], length));
            writeBuffer[offset]--;

            writeBuffer[offset + length - 1]++;
            VerifyOrQuit(!message->CompareBytes(offset, &writeBuffer[offset], length));
            writeBuffer[offset + length - 1]--;
        }

        // Verify `ReadBytes()` behavior when requested read length goes beyond available bytes in the message.

        for (uint16_t length = kMaxSize - offset + 1; length <= kMaxSize + 1; length++)
        {
            uint16_t readLength;

            memset(readBuffer, 0, sizeof(readBuffer));
            readLength = message->ReadBytes(offset, readBuffer, length);

            VerifyOrQuit(readLength < length, "Message::ReadBytes() returned longer length");
            VerifyOrQuit(readLength == kMaxSize - offset);
            VerifyOrQuit(memcmp(readBuffer, &writeBuffer[offset], readLength) == 0);
            VerifyOrQuit(memcmp(&readBuffer[readLength], zeroBuffer, kMaxSize - readLength) == 0, "read after length");

            VerifyOrQuit(!message->CompareBytes(offset, readBuffer, length));
            VerifyOrQuit(message->CompareBytes(offset, readBuffer, readLength));
        }

        // Verify `Read()` behavior when requested read length goes beyond available bytes in the message.

        for (uint16_t length = kMaxSize - offset + 1; length <= kMaxSize + 1; length++)
        {
            Error error;

            memset(readBuffer, 0, sizeof(readBuffer));

            error = message->Read(offset, readBuffer, length);

            if (length < kMaxSize - offset)
            {
                uint16_t readLength = kMaxSize - offset;

                SuccessOrQuit(error);
                VerifyOrQuit(memcmp(readBuffer, &writeBuffer[offset], readLength) == 0);
                VerifyOrQuit(memcmp(&readBuffer[readLength], zeroBuffer, kMaxSize - readLength) == 0,
                             "read after length");
            }
            else
            {
                VerifyOrQuit(error == kErrorParse);
                VerifyOrQuit(memcmp(readBuffer, zeroBuffer, sizeof(readBuffer)) == 0, "Read() updated buffer on error");
            }
        }
    }

    VerifyOrQuit(message->GetLength() == kMaxSize);

    // Test `WriteBytesFromMessage()` behavior copying between different
    // messages.

    SuccessOrQuit(messagePool->Allocate(Message::kTypeIp6, aReservedLength, message2));
    SuccessOrQuit(message2->SetLength(kMaxSize));

    for (uint16_t readOffset = 0; readOffset < kMaxSize; readOffset += kOffsetStep)
    {
        for (uint16_t writeOffset = 0; writeOffset < kMaxSize; writeOffset += kOffsetStep)
        {
            for (uint16_t length = 0; length <= kMaxSize - Max(writeOffset, readOffset); length += kLengthStep)
            {
                message2->WriteBytes(0, zeroBuffer, kMaxSize);

                message2->WriteBytesFromMessage(writeOffset, *message, readOffset, length);

                SuccessOrQuit(message2->Read(0, readBuffer, kMaxSize));

                VerifyOrQuit(memcmp(&readBuffer[0], zeroBuffer, writeOffset) == 0);
                VerifyOrQuit(memcmp(&readBuffer[writeOffset], &writeBuffer[readOffset], length) == 0);
                VerifyOrQuit(memcmp(&readBuffer[writeOffset + length], zeroBuffer, kMaxSize - length - writeOffset) ==
                             0);

                VerifyOrQuit(message->CompareBytes(readOffset, *message2, writeOffset, length));
                VerifyOrQuit(message2->CompareBytes(writeOffset, *message, readOffset, length));
            }
        }
    }

    // Verify `WriteBytesFromMessage()` behavior copying backwards within
    // same message.

    for (uint16_t readOffset = 0; readOffset < kMaxSize; readOffset++)
    {
        uint16_t length = kMaxSize - readOffset;

        message->WriteBytes(0, writeBuffer, kMaxSize);

        message->WriteBytesFromMessage(0, *message, readOffset, length);

        SuccessOrQuit(message->Read(0, readBuffer, kMaxSize));

        VerifyOrQuit(memcmp(&readBuffer[0], &writeBuffer[readOffset], length) == 0);
        VerifyOrQuit(memcmp(&readBuffer[length], &writeBuffer[length], kMaxSize - length) == 0);
    }

    // Verify `WriteBytesFromMessage()` behavior copying forward within
    // same message.

    for (uint16_t writeOffset = 0; writeOffset < kMaxSize; writeOffset++)
    {
        uint16_t length = kMaxSize - writeOffset;

        message->WriteBytes(0, writeBuffer, kMaxSize);

        message->WriteBytesFromMessage(writeOffset, *message, 0, length);

        SuccessOrQuit(message->Read(0, readBuffer, kMaxSize));

        VerifyOrQuit(memcmp(&readBuffer[0], &writeBuffer[0], writeOffset) == 0);
        VerifyOrQuit(memcmp(&readBuffer[writeOffset], &writeBuffer[0], length) == 0);
    }

    // Test `WriteBytesFromMessage()` behavior copying within same
    // message at different read and write offsets and lengths.

    for (uint16_t readOffset = 0; readOffset < kMaxSize; readOffset += kOffsetStep)
    {
        for (uint16_t writeOffset = 0; writeOffset < kMaxSize; writeOffset += kOffsetStep)
        {
            for (uint16_t length = 0; length <= kMaxSize - Max(writeOffset, readOffset); length += kLengthStep)
            {
                message->WriteBytes(0, writeBuffer, kMaxSize);

                message->WriteBytesFromMessage(writeOffset, *message, readOffset, length);

                SuccessOrQuit(message->Read(0, readBuffer, kMaxSize));

                VerifyOrQuit(memcmp(&readBuffer[0], writeBuffer, writeOffset) == 0);
                VerifyOrQuit(memcmp(&readBuffer[writeOffset], &writeBuffer[readOffset], length) == 0);
                VerifyOrQuit(memcmp(&readBuffer[writeOffset + length], &writeBuffer[writeOffset + length],
                                    kMaxSize - length - writeOffset) == 0);
            }
        }
    }

    // Verify `AppendBytesFromMessage()` with two different messages as source and destination.

    message->WriteBytes(0, writeBuffer, kMaxSize);

    for (uint16_t srcOffset = 0; srcOffset < kMaxSize; srcOffset += kOffsetStep)
    {
        for (uint16_t dstOffset = 0; dstOffset < kMaxSize; dstOffset += kOffsetStep)
        {
            for (uint16_t length = 0; length <= kMaxSize - srcOffset; length += kLengthStep)
            {
                IgnoreError(message2->SetLength(0));
                SuccessOrQuit(message2->AppendBytes(zeroBuffer, dstOffset));

                SuccessOrQuit(message2->AppendBytesFromMessage(*message, srcOffset, length));

                VerifyOrQuit(message2->CompareBytes(dstOffset, *message, srcOffset, length));
            }

            VerifyOrQuit(message2->AppendBytesFromMessage(*message, srcOffset, kMaxSize - srcOffset + 1) ==
                         kErrorParse);
        }
    }

    // Verify `AppendBytesFromMessage()` with the same message as source and destination.

    for (uint16_t srcOffset = 0; srcOffset < kMaxSize; srcOffset += kOffsetStep)
    {
        uint16_t size = kMaxSize;

        for (uint16_t length = 0; length <= kMaxSize - srcOffset; length++)
        {
            // Reset the `message` to its original size.
            IgnoreError(message->SetLength(size));

            SuccessOrQuit(message->AppendBytesFromMessage(*message, srcOffset, length));

            VerifyOrQuit(message->CompareBytes(size, *message, srcOffset, length));
        }
    }

    message.Free();
    message2.Free();

    // Verify `RemoveHeader()`

    for (uint16_t offset = 0; offset < kMaxSize; offset += kOffsetStep)
    {
        for (uint16_t length = 0; length <= kMaxSize - offset; length += kLengthStep)
        {
            SuccessOrQuit(messagePool->Allocate(Message::kTypeIp6, aReservedLength, message));
            SuccessOrQuit(message->AppendBytes(writeBuffer, kMaxSize));

            message->RemoveHeader(offset, length);

            VerifyOrQuit(message->GetLength() == kMaxSize - length);

            SuccessOrQuit(message->Read(0, readBuffer, kMaxSize - length));

            VerifyOrQuit(memcmp(&readBuffer[0], &writeBuffer[0], offset) == 0);
            VerifyOrQuit(memcmp(&readBuffer[offset], &writeBuffer[offset + length], kMaxSize - length - offset) == 0);
            message.Free();
        }
    }

    // Verify `InsertHeader()`

    for (uint16_t offset = 0; offset < kMaxSize; offset += kOffsetStep)
    {
        for (uint16_t length = 0; length <= kMaxSize; length += kLengthStep)
        {
            SuccessOrQuit(messagePool->Allocate(Message::kTypeIp6, aReservedLength, message));
            SuccessOrQuit(message->AppendBytes(writeBuffer, kMaxSize));

            SuccessOrQuit(message->InsertHeader(offset, length));

            VerifyOrQuit(message->GetLength() == kMaxSize + length);

            SuccessOrQuit(message->Read(0, readBuffer, offset));
            VerifyOrQuit(memcmp(&readBuffer[0], &writeBuffer[0], offset) == 0);

            SuccessOrQuit(message->Read(offset + length, readBuffer, kMaxSize - offset));
            VerifyOrQuit(memcmp(&readBuffer[0], &writeBuffer[offset], kMaxSize - offset) == 0);
            message.Free();
        }
    }

    testFreeInstance(instance);
}

class UnitTester
{
public:
    static void TestCloning(void)
    {
        static constexpr uint16_t kLength = 100;

        Instance    *instance;
        MessagePool *messagePool;
        uint8_t      buffer[kLength];
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        uint16_t initialFreeBuffers;
#endif

        printf("TestCloning()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        messagePool = &instance->Get<MessagePool>();
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        initialFreeBuffers = messagePool->GetFreeBufferCount();
#endif

        {
            OwnedPtr<Message> message;
            OwnedPtr<Message> clone;
            otMessage        *rawClone;

            SuccessOrQuit(messagePool->Allocate(Message::kTypeIp6, /* aReserveHeader */ 60, message));

            Random::NonCrypto::FillBuffer(buffer, sizeof(buffer));
            SuccessOrQuit(message->Append(buffer));

            VerifyOrQuit(message->GetLength() == kLength);
            VerifyOrQuit(message->GetType() == Message::kTypeIp6);
            VerifyOrQuit(message->GetReserved() == 60);

            SuccessOrQuit(message->SetPriority(Message::kPriorityHigh));
            message->SetOffset(10);
            message->SetSubType(Message::kSubTypeMle);
            message->SetLinkSecurityEnabled(true);
            message->SetLoopbackToHostAllowed(true);
            message->SetOrigin(Message::kOriginHostUntrusted);

            SuccessOrQuit(message->Clone<kSameReservedHeader>(clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetLength() == message->GetLength());
            VerifyOrQuit(clone->GetPriority() == message->GetPriority());
            VerifyOrQuit(clone->GetReserved() == message->GetReserved());
            VerifyOrQuit(clone->GetOffset() == message->GetOffset());
            VerifyOrQuit(clone->GetType() == message->GetType());
            VerifyOrQuit(clone->GetSubType() == message->GetSubType());
            VerifyOrQuit(clone->IsLinkSecurityEnabled() == message->IsLinkSecurityEnabled());
            VerifyOrQuit(clone->IsLoopbackToHostAllowed() == message->IsLoopbackToHostAllowed());
            VerifyOrQuit(clone->GetOrigin() == message->GetOrigin());
            VerifyOrQuit(clone->Compare(0, buffer));
            VerifyOrQuit(clone->CompareBytes(0, buffer, kLength));

            SuccessOrQuit(message->Clone<kNoReservedHeader>(clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetLength() == message->GetLength());
            VerifyOrQuit(clone->GetPriority() == message->GetPriority());
            VerifyOrQuit(clone->GetReserved() == 0);
            VerifyOrQuit(clone->GetOffset() == message->GetOffset());
            VerifyOrQuit(clone->Compare(0, buffer));

            SuccessOrQuit(message->Clone<kSameReservedHeader>(kLength / 2, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetLength() == kLength / 2);
            VerifyOrQuit(clone->GetPriority() == message->GetPriority());
            VerifyOrQuit(clone->GetReserved() == message->GetReserved());
            VerifyOrQuit(clone->GetOffset() == 10);
            VerifyOrQuit(clone->CompareBytes(0, buffer, kLength / 2));

            message->SetOffset(80);

            SuccessOrQuit(message->Clone<kSameReservedHeader>(kLength / 2, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetLength() == kLength / 2);
            VerifyOrQuit(clone->GetPriority() == message->GetPriority());
            VerifyOrQuit(clone->GetReserved() == message->GetReserved());
            VerifyOrQuit(clone->GetOffset() == kLength / 2);
            VerifyOrQuit(clone->CompareBytes(0, buffer, kLength / 2));

            SuccessOrQuit(message->Clone<kNoReservedHeader>(kLength / 2, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetLength() == kLength / 2);
            VerifyOrQuit(clone->GetPriority() == message->GetPriority());
            VerifyOrQuit(clone->GetReserved() == 0);
            VerifyOrQuit(clone->GetOffset() == kLength / 2);
            VerifyOrQuit(clone->CompareBytes(0, buffer, kLength / 2));

            SuccessOrQuit(message->Clone(message->GetLength(), 0, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetLength() == message->GetLength());
            VerifyOrQuit(clone->GetPriority() == message->GetPriority());
            VerifyOrQuit(clone->GetReserved() == 0);
            VerifyOrQuit(clone->GetOffset() == 80);
            VerifyOrQuit(clone->Compare(0, buffer));

            SuccessOrQuit(message->Clone(kLength / 4, 40, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetLength() == kLength / 4);
            VerifyOrQuit(clone->GetReserved() == 40);
            VerifyOrQuit(clone->GetOffset() == kLength / 4);
            VerifyOrQuit(clone->CompareBytes(0, buffer, kLength / 4));

            rawClone = otMessageClone(message.Get());
            VerifyOrQuit(rawClone != nullptr);
            VerifyOrQuit(AsCoreType(rawClone).GetLength() == message->GetLength());
            VerifyOrQuit(AsCoreType(rawClone).GetPriority() == message->GetPriority());
            VerifyOrQuit(AsCoreType(rawClone).GetReserved() == 0);
            VerifyOrQuit(AsCoreType(rawClone).GetOffset() == message->GetOffset());
            VerifyOrQuit(AsCoreType(rawClone).Compare(0, buffer));
            otMessageFree(rawClone);

            // Self-cloning
            SuccessOrQuit(message->Clone<kSameReservedHeader>(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetLength() == kLength);
            VerifyOrQuit(message->GetReserved() == 60);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityHigh);
            VerifyOrQuit(message->GetOffset() == 80);
            VerifyOrQuit(message->Compare(0, buffer));

            SuccessOrQuit(message->Clone<kNoReservedHeader>(kLength / 4, message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetLength() == kLength / 4);
            VerifyOrQuit(message->GetReserved() == 0);
            VerifyOrQuit(message->GetOffset() == kLength / 4);
            VerifyOrQuit(message->CompareBytes(0, buffer, kLength / 4));

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            {
                OwnedPtr<Message> largeMessage;
                MessageQueue      poolExhaustionQueue;

                SuccessOrQuit(messagePool->Allocate(Message::kTypeIp6, largeMessage));
                SuccessOrQuit(largeMessage->SetLength(Buffer::kSize * 2));
                VerifyOrQuit(largeMessage->GetBufferCount() > 1);

                SuccessOrQuit(message->Clone<kNoReservedHeader>(clone));
                VerifyOrQuit(message->GetBufferCount() == 1);
                VerifyOrQuit(clone->GetBufferCount() == 1);

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                // Non-aliased cloning frees held buffers before allocating.
                SuccessOrQuit(message->Clone<kNoReservedHeader>(clone));
                VerifyOrQuit(clone != nullptr);
                VerifyOrQuit(clone->GetLength() == kLength / 4);
                VerifyOrQuit(clone->CompareBytes(0, buffer, kLength / 4));

                // Non-aliased OOM clears previously non-null target and releases partial buffers.
                VerifyOrQuit(largeMessage->Clone<kNoReservedHeader>(clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);
                VerifyOrQuit(messagePool->GetFreeBufferCount() == 1);

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                VerifyOrQuit(message->Clone<kSameReservedHeader>(clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                VerifyOrQuit(message->Clone<kNoReservedHeader>(clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                VerifyOrQuit(message->Clone<kSameReservedHeader>(kLength / 4, clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                VerifyOrQuit(message->Clone<kNoReservedHeader>(kLength / 4, clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                VerifyOrQuit(message->Clone(kLength / 4, 40, clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                VerifyOrQuit(otMessageClone(message.Get()) == nullptr);

                // Self-aliased cloning on OOM frees the existing message and sets the pointer to null.
                VerifyOrQuit(message->Clone<kSameReservedHeader>(message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);
                VerifyOrQuit(messagePool->GetFreeBufferCount() == 1);

                // Self-aliased cloning failing mid-copy (1 free buffer, needs >1) frees both without leaking.
                VerifyOrQuit(largeMessage->Clone<kNoReservedHeader>(largeMessage) == kErrorNoBufs);
                VerifyOrQuit(largeMessage == nullptr);

                poolExhaustionQueue.DequeueAndFreeAll();
            }
#endif // !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(messagePool->GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }

    static void TestMaxLength(void)
    {
        static constexpr uint16_t kMaxLength     = NumericLimits<uint16_t>::kMax;
        static constexpr uint16_t kReserved      = 48;
        static constexpr uint16_t kPayloadLength = 100;
        static const uint8_t      kPattern[]     = {0x12, 0x34, 0x56, 0x78};

        Instance         *instance;
        MessagePool      *messagePool;
        OwnedPtr<Message> message;
        uint16_t          expectedBuffers;
        uint16_t          initialBuffers;
        uint16_t          maxPrependBuffers;
        uint16_t          overflowPrepend;
        uint8_t           header[kReserved];

        printf("TestMaxLength()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        messagePool = &instance->Get<MessagePool>();

        expectedBuffers = static_cast<uint16_t>(
            1 + DivideAndRoundUp<uint32_t>(kMaxLength - Message::kHeadBufferDataSize, Message::kBufferDataSize));

        SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, /* aReserveHeader */ 0, message));

        VerifyOrQuit(message->PrependBytes(nullptr, kMaxLength) == kErrorNoBufs);
        VerifyOrQuit(message->GetReserved() == 0);
        VerifyOrQuit(message->GetLength() == 0);
        VerifyOrQuit(message->GetBufferCount() == 1);

        SuccessOrQuit(message->SetLength(kPayloadLength));
        initialBuffers    = message->GetBufferCount();
        maxPrependBuffers = (kMaxLength - kPayloadLength) / Message::kBufferDataSize;
        overflowPrepend   = static_cast<uint16_t>(maxPrependBuffers * Message::kBufferDataSize + 1);
        VerifyOrQuit(message->PrependBytes(nullptr, overflowPrepend) == kErrorNoBufs);
        VerifyOrQuit(message->GetReserved() == 0);
        VerifyOrQuit(message->GetLength() == kPayloadLength);
        VerifyOrQuit(message->GetBufferCount() == initialBuffers);

        SuccessOrQuit(message->SetLength(0));

        if (static_cast<uint32_t>(messagePool->GetFreeBufferCount()) + message->GetBufferCount() >= expectedBuffers)
        {
            SuccessOrQuit(message->SetLength(kMaxLength));
            VerifyOrQuit(message->GetLength() == kMaxLength);
            VerifyOrQuit(message->GetBufferCount() == expectedBuffers);

            message->WriteBytes(kMaxLength - sizeof(kPattern), kPattern, sizeof(kPattern));
            VerifyOrQuit(message->Compare(kMaxLength - sizeof(kPattern), kPattern));

            VerifyOrQuit(message->IncreaseLength(1) == kErrorNoBufs);
            VerifyOrQuit(message->PrependBytes(kPattern, 1) == kErrorNoBufs);
            VerifyOrQuit(message->GetLength() == kMaxLength);
            VerifyOrQuit(message->GetBufferCount() == expectedBuffers);

            SuccessOrQuit(message->SetLength(0));
            VerifyOrQuit(message->GetBufferCount() == 1);
        }
        else
        {
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            uint16_t freeBuffers = messagePool->GetFreeBufferCount();
#endif

            VerifyOrQuit(message->SetLength(kMaxLength) == kErrorNoBufs);
            VerifyOrQuit(message->GetLength() == 0);
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(message->GetBufferCount() == freeBuffers + 1);
#endif
        }

        SuccessOrQuit(messagePool->Allocate(Message::kTypeIp6, kReserved, message));

        if (static_cast<uint32_t>(messagePool->GetFreeBufferCount()) + message->GetBufferCount() >= expectedBuffers)
        {
            Random::NonCrypto::FillBuffer(header, sizeof(header));

            SuccessOrQuit(message->SetLength(kMaxLength - kReserved));
            VerifyOrQuit(message->GetBufferCount() == expectedBuffers);
            VerifyOrQuit(message->IncreaseLength(1) == kErrorNoBufs);

            message->SetOffset(kMaxLength - kReserved);
            SuccessOrQuit(message->PrependBytes(header, sizeof(header)));
            VerifyOrQuit(message->GetReserved() == 0);
            VerifyOrQuit(message->GetLength() == kMaxLength);
            VerifyOrQuit(message->GetOffset() == kMaxLength);
            VerifyOrQuit(message->Compare(0, header));

            VerifyOrQuit(message->PrependBytes(header, 1) == kErrorNoBufs);
            VerifyOrQuit(message->GetReserved() == 0);
            VerifyOrQuit(message->GetLength() == kMaxLength);
        }

        message.Free();

        if (messagePool->GetFreeBufferCount() >= expectedBuffers)
        {
            SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, kMaxLength, message));
            VerifyOrQuit(message->GetReserved() == kMaxLength);
            VerifyOrQuit(message->GetLength() == 0);
            VerifyOrQuit(message->GetBufferCount() == expectedBuffers);
            VerifyOrQuit(message->SetLength(1) == kErrorNoBufs);

            SuccessOrQuit(message->PrependBytes(kPattern, sizeof(kPattern)));
            VerifyOrQuit(message->GetReserved() == kMaxLength - sizeof(kPattern));
            VerifyOrQuit(message->GetLength() == sizeof(kPattern));
            VerifyOrQuit(message->Compare(0, kPattern));

            message.Free();
        }
        else
        {
            VerifyOrQuit(messagePool->Allocate(Message::kTypeOther, kMaxLength, message) == kErrorNoBufs);
            VerifyOrQuit(message == nullptr);
        }

        testFreeInstance(instance);
    }

    static void TestMessagePoolOwnedPtr(void)
    {
        static constexpr uint16_t kReserveHeader = 16;

        Instance *instance;
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        uint16_t initialFreeBuffers;
#endif

        printf("TestMessagePoolOwnedPtr()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

        {
            MessagePool      &messagePool = instance->Get<MessagePool>();
            OwnedPtr<Message> message;
            Message::Settings settings(kNoLinkSecurity, Message::kPriorityHigh);
            Message::Settings invalidSettings(kWithLinkSecurity,
                                              static_cast<Message::Priority>(Message::kNumPriorities));

            SuccessOrQuit(messagePool.Allocate(Message::kTypeOther, message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetType() == Message::kTypeOther);
            VerifyOrQuit(message->GetReserved() == 0);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityNormal);
            VerifyOrQuit(message->IsLinkSecurityEnabled());

            SuccessOrQuit(messagePool.Allocate(Message::kTypeSupervision, kReserveHeader, message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetType() == Message::kTypeSupervision);
            VerifyOrQuit(message->GetReserved() == kReserveHeader);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityNormal);
            VerifyOrQuit(message->IsLinkSecurityEnabled());

            VerifyOrQuit(messagePool.Allocate(Message::kTypeIp6, kReserveHeader, invalidSettings, message) ==
                         kErrorInvalidArgs);
            VerifyOrQuit(message == nullptr);

            SuccessOrQuit(messagePool.Allocate(Message::kTypeIp6, kReserveHeader, settings, message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetType() == Message::kTypeIp6);
            VerifyOrQuit(message->GetReserved() == kReserveHeader);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityHigh);
            VerifyOrQuit(!message->IsLinkSecurityEnabled());

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            {
                MessageQueue poolExhaustionQueue;

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                // Re-allocating into a non-null `OwnedPtr` frees its held buffer(s) first.
                SuccessOrQuit(messagePool.Allocate(Message::kTypeBle, kReserveHeader, message));
                VerifyOrQuit(message != nullptr);
                VerifyOrQuit(message->GetType() == Message::kTypeBle);
                VerifyOrQuit(message->GetReserved() == kReserveHeader);
                VerifyOrQuit(message->GetPriority() == Message::kPriorityNormal);
                VerifyOrQuit(message->IsLinkSecurityEnabled());

                SuccessOrQuit(messagePool.Allocate(Message::kType6lowpan, kReserveHeader, settings, message));
                VerifyOrQuit(message != nullptr);
                VerifyOrQuit(message->GetType() == Message::kType6lowpan);
                VerifyOrQuit(message->GetReserved() == kReserveHeader);
                VerifyOrQuit(message->GetPriority() == Message::kPriorityHigh);
                VerifyOrQuit(!message->IsLinkSecurityEnabled());

                SuccessOrQuit(messagePool.Allocate(Message::kTypeOther, message));
                VerifyOrQuit(message != nullptr);
                VerifyOrQuit(message->GetType() == Message::kTypeOther);
                VerifyOrQuit(message->GetReserved() == 0);
                VerifyOrQuit(message->GetPriority() == Message::kPriorityNormal);
                VerifyOrQuit(message->IsLinkSecurityEnabled());
                VerifyOrQuit(message->GetBufferCount() == 1);

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                // Re-allocating into a non-null `OwnedPtr` that still exceeds free buffers fails and clears it.
                VerifyOrQuit(messagePool.Allocate(Message::kTypeOther, Buffer::kSize, message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);
                VerifyOrQuit(messagePool.GetFreeBufferCount() == 1);

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                VerifyOrQuit(messagePool.Allocate(Message::kTypeOther, message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                VerifyOrQuit(messagePool.Allocate(Message::kTypeOther, kReserveHeader, message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                VerifyOrQuit(messagePool.Allocate(Message::kTypeIp6, kReserveHeader, settings, message) ==
                             kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                VerifyOrQuit(messagePool.Allocate(Message::kTypeIp6, kReserveHeader, invalidSettings, message) ==
                             kErrorInvalidArgs);
                VerifyOrQuit(message == nullptr);

                poolExhaustionQueue.DequeueAndFreeAll();
            }
#endif // !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }

    static void TestRemoveHeaderReclaim(void)
    {
        static constexpr uint16_t kPayloadSize = Message::kBufferDataSize * 4 + 37;
        static const uint16_t     kSteps[] = {1, 7, 19, 63, Message::kBufferDataSize, Message::kBufferDataSize * 2 + 5};
        static const uint16_t     kInitReserved[]     = {0, 50, Message::kHeadBufferDataSize, Message::kBufferDataSize};
        static const uint16_t     kBoundaryReserved[] = {0, static_cast<uint16_t>(Message::kHeadBufferDataSize - 1),
                                                         Message::kHeadBufferDataSize,
                                                         static_cast<uint16_t>(Message::kBufferDataSize - 1)};
        static const uint16_t     kBoundaryRemaining[] = {1, 5, Message::kBufferDataSize + 17};
        static const uint16_t     kNoOpReserved[]      = {50, Message::kBufferDataSize + 10};

        Instance         *instance;
        MessagePool      *messagePool;
        OwnedPtr<Message> message;
        uint8_t           payload[kPayloadSize];
        uint8_t           readBuf[kPayloadSize];
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        uint16_t initialFreeBuffers;
#endif

        printf("TestRemoveHeaderReclaim()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        messagePool = &instance->Get<MessagePool>();
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        initialFreeBuffers = messagePool->GetFreeBufferCount();
#endif

        Random::NonCrypto::FillBuffer(payload, sizeof(payload));

        for (uint16_t initReserved : kInitReserved)
        {
            for (uint16_t stepSize : kSteps)
            {
                const Message *origPtr;
                uint16_t       expectedOffset = 75;
                uint16_t       consumed       = 0;

                SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, initReserved, message));
                origPtr = message.Get();
                SuccessOrQuit(message->SetPriority(Message::kPriorityHigh));
                message->SetOrigin(Message::kOriginHostUntrusted);
                SuccessOrQuit(message->AppendBytes(payload, sizeof(payload)));
                message->SetOffset(expectedOffset);

                while (consumed < sizeof(payload))
                {
                    uint16_t prevBuffers = message->GetBufferCount();
                    uint16_t remaining   = static_cast<uint16_t>(sizeof(payload) - consumed);
                    uint16_t step        = Min(stepSize, remaining);

                    message->RemoveHeader(step);
                    consumed       = static_cast<uint16_t>(consumed + step);
                    expectedOffset = (expectedOffset > step) ? static_cast<uint16_t>(expectedOffset - step) : 0;

                    VerifyOrQuit(message.Get() == origPtr);
                    VerifyOrQuit(message->GetLength() == sizeof(payload) - consumed);
                    VerifyOrQuit(message->GetReserved() < Message::kBufferDataSize);
                    VerifyOrQuit(message->GetOffset() == expectedOffset);
                    VerifyOrQuit(message->GetBufferCount() <= prevBuffers);
                    VerifyOrQuit(message->GetBufferCount() == ExpectedBufferCount(static_cast<uint16_t>(
                                                                  message->GetReserved() + message->GetLength())));
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
                    VerifyOrQuit(messagePool->GetFreeBufferCount() == initialFreeBuffers - message->GetBufferCount());
#endif
                    VerifyOrQuit(message->GetPriority() == Message::kPriorityHigh);
                    VerifyOrQuit(message->GetOrigin() == Message::kOriginHostUntrusted);

                    if (message->GetLength() > 0)
                    {
                        SuccessOrQuit(message->Read(0, readBuf, message->GetLength()));
                        VerifyOrQuit(memcmp(readBuf, payload + consumed, message->GetLength()) == 0);
                    }
                    else
                    {
                        VerifyOrQuit(message->GetReserved() == 0);
                        VerifyOrQuit(message->GetOffset() == 0);
                        VerifyOrQuit(message->GetBufferCount() == 1);
                    }
                }

                message.Free();
            }
        }

        for (uint16_t numReclaim = 1; numReclaim <= 2; numReclaim++)
        {
            for (uint16_t targetReserved : kBoundaryReserved)
            {
                for (uint16_t remaining : kBoundaryRemaining)
                {
                    uint16_t removeLen = static_cast<uint16_t>(numReclaim * Message::kBufferDataSize + targetReserved);
                    uint16_t totalLen  = static_cast<uint16_t>(removeLen + remaining);

                    SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, 0, message));
                    SuccessOrQuit(message->AppendBytes(payload, totalLen));
                    message->RemoveHeader(removeLen);

                    VerifyOrQuit(message->GetLength() == remaining);
                    VerifyOrQuit(message->GetReserved() == targetReserved);
                    VerifyOrQuit(message->GetBufferCount() ==
                                 ExpectedBufferCount(static_cast<uint16_t>(targetReserved + remaining)));
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
                    VerifyOrQuit(messagePool->GetFreeBufferCount() == initialFreeBuffers - message->GetBufferCount());
#endif
                    SuccessOrQuit(message->Read(0, readBuf, remaining));
                    VerifyOrQuit(memcmp(readBuf, payload + removeLen, remaining) == 0);

                    message->RemoveHeader(remaining);
                    VerifyOrQuit(message->GetLength() == 0);
                    VerifyOrQuit(message->GetReserved() == 0);
                    VerifyOrQuit(message->GetBufferCount() == 1);
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
                    VerifyOrQuit(messagePool->GetFreeBufferCount() == initialFreeBuffers - 1);
#endif
                    message.Free();
                }
            }
        }

        for (uint16_t reserved : kNoOpReserved)
        {
            SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, reserved, message));
            message->RemoveHeader(0);
            VerifyOrQuit(message->GetLength() == 0);
            VerifyOrQuit(message->GetReserved() == reserved);
            VerifyOrQuit(message->GetBufferCount() == ExpectedBufferCount(reserved));

            SuccessOrQuit(message->AppendBytes(payload, 50));
            message->RemoveHeader(0);
            VerifyOrQuit(message->GetLength() == 50);
            VerifyOrQuit(message->GetReserved() == reserved);
            VerifyOrQuit(message->GetBufferCount() == ExpectedBufferCount(static_cast<uint16_t>(reserved + 50)));
            SuccessOrQuit(message->Read(0, readBuf, 50));
            VerifyOrQuit(memcmp(readBuf, payload, 50) == 0);

            message->RemoveHeader(50);
            VerifyOrQuit(message->GetLength() == 0);
            VerifyOrQuit(message->GetReserved() == 0);
            VerifyOrQuit(message->GetBufferCount() == 1);
            message.Free();
        }

        {
            static const uint16_t kQueueSteps[] = {Message::kBufferDataSize + 7, Message::kBufferDataSize * 2};

            MessageQueue      queue;
            OwnedPtr<Message> beforeMsg;
            OwnedPtr<Message> afterMsg;
            Message          *beforePtr;
            Message          *queuedPtr;
            Message          *afterPtr;
            uint16_t          queuedConsumed = 0;

            SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, beforeMsg));
            SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, message));
            SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, afterMsg));
            SuccessOrQuit(message->AppendBytes(payload, sizeof(payload)));

            beforePtr = beforeMsg.Release();
            queuedPtr = message.Release();
            afterPtr  = afterMsg.Release();

            queue.Enqueue(*beforePtr);
            queue.Enqueue(*queuedPtr);
            queue.Enqueue(*afterPtr);

            for (uint16_t queueStep : kQueueSteps)
            {
                queuedPtr->RemoveHeader(queueStep);
                queuedConsumed = static_cast<uint16_t>(queuedConsumed + queueStep);

                VerifyOrQuit(queuedPtr->IsInAQueue());
                VerifyOrQuit(queue.GetHead() == beforePtr);
                VerifyOrQuit(beforePtr->GetNext() == queuedPtr);
                VerifyOrQuit(queuedPtr->GetNext() == afterPtr);
                VerifyOrQuit(afterPtr->GetNext() == nullptr);
                VerifyOrQuit(queuedPtr->GetLength() == sizeof(payload) - queuedConsumed);
                VerifyOrQuit(queuedPtr->GetReserved() < Message::kBufferDataSize);
                VerifyOrQuit(queuedPtr->GetBufferCount() == ExpectedBufferCount(static_cast<uint16_t>(
                                                                queuedPtr->GetReserved() + queuedPtr->GetLength())));
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
                VerifyOrQuit(messagePool->GetFreeBufferCount() == initialFreeBuffers - beforePtr->GetBufferCount() -
                                                                      queuedPtr->GetBufferCount() -
                                                                      afterPtr->GetBufferCount());
#endif
                SuccessOrQuit(queuedPtr->Read(0, readBuf, queuedPtr->GetLength()));
                VerifyOrQuit(memcmp(readBuf, payload + queuedConsumed, queuedPtr->GetLength()) == 0);
            }

            queuedPtr->RemoveHeader(queuedPtr->GetLength());
            VerifyOrQuit(queuedPtr->IsInAQueue());
            VerifyOrQuit(queue.GetHead() == beforePtr);
            VerifyOrQuit(beforePtr->GetNext() == queuedPtr);
            VerifyOrQuit(queuedPtr->GetNext() == afterPtr);
            VerifyOrQuit(afterPtr->GetNext() == nullptr);
            VerifyOrQuit(queuedPtr->GetLength() == 0);
            VerifyOrQuit(queuedPtr->GetReserved() == 0);
            VerifyOrQuit(queuedPtr->GetBufferCount() == 1);
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(messagePool->GetFreeBufferCount() == initialFreeBuffers - 3);
#endif

            queue.DequeueAndFree(*queuedPtr);
            VerifyOrQuit(queue.GetHead() == beforePtr);
            VerifyOrQuit(beforePtr->GetNext() == afterPtr);
            VerifyOrQuit(afterPtr->GetNext() == nullptr);

            queue.DequeueAndFreeAll();
        }

        {
            static constexpr uint16_t kOffset     = 25;
            static constexpr uint16_t kRemoveLen1 = Message::kBufferDataSize + 13;
            static constexpr uint16_t kRemoveLen2 = Message::kBufferDataSize * 2 + 11;

            SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, message));
            SuccessOrQuit(message->AppendBytes(payload, sizeof(payload)));
            message->RemoveHeader(0, kRemoveLen1);
            VerifyOrQuit(message->GetLength() == sizeof(payload) - kRemoveLen1);
            VerifyOrQuit(message->GetReserved() < Message::kBufferDataSize);
            VerifyOrQuit(message->GetBufferCount() ==
                         ExpectedBufferCount(static_cast<uint16_t>(message->GetReserved() + message->GetLength())));
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(messagePool->GetFreeBufferCount() == initialFreeBuffers - message->GetBufferCount());
#endif
            SuccessOrQuit(message->Read(0, readBuf, message->GetLength()));
            VerifyOrQuit(memcmp(readBuf, payload + kRemoveLen1, message->GetLength()) == 0);
            message.Free();

            SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, message));
            SuccessOrQuit(message->AppendBytes(payload, sizeof(payload)));
            message->RemoveHeader(kOffset, kRemoveLen2);
            VerifyOrQuit(message->GetLength() == sizeof(payload) - kRemoveLen2);
            VerifyOrQuit(message->GetReserved() < Message::kBufferDataSize);
            VerifyOrQuit(message->GetBufferCount() ==
                         ExpectedBufferCount(static_cast<uint16_t>(message->GetReserved() + message->GetLength())));
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(messagePool->GetFreeBufferCount() == initialFreeBuffers - message->GetBufferCount());
#endif
            SuccessOrQuit(message->Read(0, readBuf, message->GetLength()));
            VerifyOrQuit(memcmp(readBuf, payload, kOffset) == 0);
            VerifyOrQuit(memcmp(readBuf + kOffset, payload + kOffset + kRemoveLen2, message->GetLength() - kOffset) ==
                         0);

            message->RemoveHeader(0, message->GetLength());
            VerifyOrQuit(message->GetLength() == 0);
            VerifyOrQuit(message->GetReserved() == 0);
            VerifyOrQuit(message->GetBufferCount() == 1);
            message.Free();
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(messagePool->GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }

#if OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE || OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    static void TestTcpBufferQuota(void)
    {
        Instance         *instance    = testInitInstance();
        MessagePool      *messagePool = &instance->Get<MessagePool>();
        OwnedPtr<Message> msg;
        OwnedPtr<Message> clone;
        uint16_t          limit;

        printf("TestTcpBufferQuota\n");

        VerifyOrQuit(instance != nullptr);
        VerifyOrQuit(messagePool->GetTcpBufferCount() == 0);

        limit = messagePool->GetTcpBufferLimit();

        // Verify `GetFreeSpaceInLastBuffer()` across head and continuation boundaries.
#if OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
        {
            SuccessOrQuit(messagePool->Allocate(Message::kTypeTcp, msg));
            VerifyOrQuit(msg->GetFreeSpaceInLastBuffer() == Message::kHeadBufferDataSize);

            SuccessOrQuit(msg->SetLength(Message::kHeadBufferDataSize));
            VerifyOrQuit(msg->GetFreeSpaceInLastBuffer() == 0);
            VerifyOrQuit(msg->GetBufferCount() == 1);
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 1);

            SuccessOrQuit(msg->SetLength(Message::kHeadBufferDataSize + 1));
            VerifyOrQuit(msg->GetFreeSpaceInLastBuffer() == Message::kBufferDataSize - 1);
            VerifyOrQuit(msg->GetBufferCount() == 2);
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 2);

            SuccessOrQuit(msg->SetLength(Message::kHeadBufferDataSize + Message::kBufferDataSize));
            VerifyOrQuit(msg->GetFreeSpaceInLastBuffer() == 0);
            VerifyOrQuit(msg->GetBufferCount() == 2);

            msg->RemoveHeader(20);
            VerifyOrQuit(msg->GetFreeSpaceInLastBuffer() == 0);
            VerifyOrQuit(msg->GetBufferCount() == 2);
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 2);

            msg->RemoveHeader(Message::kBufferDataSize);
            VerifyOrQuit(msg->GetBufferCount() == 1);
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 1);

            msg.Free();
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 0);
        }
#endif

        // Verify `PrependBytes()`, `Clone()`, and `SetType()` update `mNumTcpBuffers` accurately.
        {
            uint8_t data[32];

            memset(data, 0xab, sizeof(data));

            SuccessOrQuit(messagePool->Allocate(Message::kTypeTcp, msg));
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 1);
            SuccessOrQuit(msg->SetLength(Message::kHeadBufferDataSize));
            SuccessOrQuit(msg->PrependBytes(data, sizeof(data)));
            VerifyOrQuit(msg->GetBufferCount() == 2);
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 2);

            SuccessOrQuit(msg->Clone<kNoReservedHeader>(clone));
            VerifyOrQuit(clone->GetType() == Message::kTypeTcp);
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 2 + clone->GetBufferCount());
            clone.Free();
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 2);

            msg->SetType(Message::kTypeOther);
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 0);
            msg->SetType(Message::kTypeTcp);
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 2);
            msg.Free();
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 0);
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        {
            MessageQueue heldTcp;
            MessageQueue heldOther;
            uint16_t     initialFree = messagePool->GetFreeBufferCount();
            uint16_t     total       = messagePool->GetTotalBufferCount();
            uint16_t     percentLimit =
                static_cast<uint16_t>((static_cast<uint32_t>(total) * MessagePool::kTcpMaxBufferPercent) / 100);
            uint16_t reservedLimit = static_cast<uint16_t>(total - Min(total, MessagePool::kTcpMinReservedBuffers));

            VerifyOrQuit(limit == Min(percentLimit, reservedLimit));
            VerifyOrQuit(limit > 0);
            VerifyOrQuit(messagePool->GetAvailableTcpBufferCount() == limit);

            for (uint16_t i = 0; i < limit; i++)
            {
                SuccessOrQuit(messagePool->Allocate(Message::kTypeTcp, msg));
                heldTcp.Enqueue(*msg.Release());
            }

            VerifyOrQuit(messagePool->GetTcpBufferCount() == limit);
            VerifyOrQuit(messagePool->GetAvailableTcpBufferCount() == 0);
            VerifyOrQuit(messagePool->Allocate(Message::kTypeTcp, msg) == kErrorNoBufs);
            VerifyOrQuit(msg == nullptr);
            VerifyOrQuit(messagePool->GetTcpBufferCount() == limit);

            // Non-TCP allocations still succeed while TCP is at its ceiling.
            SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, msg));
            VerifyOrQuit(messagePool->GetTcpBufferCount() == limit);
            msg.Free();

            heldTcp.DequeueAndFreeAll();
            VerifyOrQuit(messagePool->GetTcpBufferCount() == 0);
            VerifyOrQuit(messagePool->GetFreeBufferCount() == initialFree);

            // Verify live reserved headroom floor blocks TCP allocations without evicting.
            while (messagePool->GetFreeBufferCount() > MessagePool::kTcpMinReservedBuffers)
            {
                SuccessOrQuit(messagePool->Allocate(Message::kTypeOther, msg));
                heldOther.Enqueue(*msg.Release());
            }

            VerifyOrQuit(messagePool->GetAvailableTcpBufferCount() == 0);
            VerifyOrQuit(messagePool->Allocate(Message::kTypeTcp, msg) == kErrorNoBufs);
            VerifyOrQuit(messagePool->GetFreeBufferCount() == MessagePool::kTcpMinReservedBuffers);

            heldOther.DequeueAndFreeAll();
            VerifyOrQuit(messagePool->GetFreeBufferCount() == initialFree);
        }
#elif OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE
        VerifyOrQuit(limit == NumericLimits<uint16_t>::kMax);
        VerifyOrQuit(messagePool->GetAvailableTcpBufferCount() == NumericLimits<uint16_t>::kMax);
#else
        OT_UNUSED_VARIABLE(limit);
#endif

        testFreeInstance(instance);
    }
#endif // OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE || OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE

private:
    static uint16_t ExpectedBufferCount(uint16_t aTotalSize)
    {
        uint16_t count = 1;

        if (aTotalSize > Message::kHeadBufferDataSize)
        {
            count += static_cast<uint16_t>(
                DivideAndRoundUp<uint32_t>(aTotalSize - Message::kHeadBufferDataSize, Message::kBufferDataSize));
        }

        return count;
    }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    static void ExhaustMessagePool(Instance &aInstance, MessageQueue &aQueue)
    {
        OwnedPtr<Message> message;

        while (aInstance.Get<MessagePool>().Allocate(Message::kTypeOther, message) == kErrorNone)
        {
            aQueue.Enqueue(message.PassOwnership());
        }

        VerifyOrQuit(aInstance.Get<MessagePool>().GetFreeBufferCount() == 0);
    }
#endif
};

void TestAppender(void)
{
    const uint8_t kData1[] = {0x01, 0x02, 0x03, 0x04};
    const uint8_t kData2[] = {0xff, 0xee, 0xdd, 0xcc, 0xbb, 0xaa};

    static constexpr uint16_t kMaxBufferSize = sizeof(kData1) * 2 + sizeof(kData2);

    Instance               *instance;
    OwnedPtr<Message>       message;
    uint8_t                 buffer[kMaxBufferSize];
    uint8_t                 zeroBuffer[kMaxBufferSize];
    Appender                bufAppender(buffer, sizeof(buffer));
    Data<kWithUint16Length> data;

    printf("TestAppender\n");

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    SuccessOrQuit(instance->Get<MessagePool>().Allocate(Message::kTypeIp6, message));

    memset(buffer, 0, sizeof(buffer));
    memset(zeroBuffer, 0, sizeof(zeroBuffer));

    // Test Buffer Appender
    VerifyOrQuit(bufAppender.GetType() == Appender::kBuffer);
    VerifyOrQuit(bufAppender.GetBufferStart() == buffer);
    VerifyOrQuit(bufAppender.GetAppendedLength() == 0);

    SuccessOrQuit(bufAppender.AppendBytes(kData1, sizeof(kData1)));
    DumpBuffer("Data1", buffer, sizeof(buffer));
    VerifyOrQuit(bufAppender.GetAppendedLength() == sizeof(kData1));
    VerifyOrQuit(bufAppender.GetBufferStart() == buffer);
    VerifyOrQuit(memcmp(buffer, kData1, sizeof(kData1)) == 0);
    VerifyOrQuit(memcmp(buffer + sizeof(kData1), zeroBuffer, sizeof(buffer) - sizeof(kData1)) == 0);

    SuccessOrQuit(bufAppender.AppendBytes(kData2, sizeof(kData2)));
    DumpBuffer("Data1+Data2", buffer, sizeof(buffer));
    VerifyOrQuit(bufAppender.GetAppendedLength() == sizeof(kData1) + sizeof(kData2));
    VerifyOrQuit(bufAppender.GetBufferStart() == buffer);
    VerifyOrQuit(memcmp(buffer, kData1, sizeof(kData1)) == 0);
    VerifyOrQuit(memcmp(buffer + sizeof(kData1), kData2, sizeof(kData2)) == 0);
    VerifyOrQuit(memcmp(buffer + sizeof(kData1) + sizeof(kData2), zeroBuffer,
                        sizeof(buffer) - sizeof(kData1) - sizeof(kData2)) == 0);

    VerifyOrQuit(bufAppender.Append(kData2) == kErrorNoBufs);

    SuccessOrQuit(bufAppender.AppendBytes(kData1, sizeof(kData1)));
    DumpBuffer("Data1+Data2+Data1", buffer, sizeof(buffer));
    VerifyOrQuit(bufAppender.GetAppendedLength() == sizeof(kData1) + sizeof(kData2) + sizeof(kData1));
    VerifyOrQuit(bufAppender.GetBufferStart() == buffer);
    VerifyOrQuit(memcmp(buffer, kData1, sizeof(kData1)) == 0);
    VerifyOrQuit(memcmp(buffer + sizeof(kData1), kData2, sizeof(kData2)) == 0);
    VerifyOrQuit(memcmp(buffer + sizeof(kData1) + sizeof(kData2), kData1, sizeof(kData1)) == 0);

    VerifyOrQuit(bufAppender.Append<uint8_t>(0) == kErrorNoBufs);

    bufAppender.GetAsData(data);
    VerifyOrQuit(data.GetBytes() == buffer);
    VerifyOrQuit(data.GetLength() == sizeof(buffer));

    // Test Message Appender

    SuccessOrQuit(message->Append(kData2));
    VerifyOrQuit(message->Compare(0, kData2));

    {
        Appender msgAppender(*message);
        uint16_t offset = message->GetLength();

        VerifyOrQuit(msgAppender.GetType() == Appender::kMessage);

        SuccessOrQuit(msgAppender.AppendBytes(kData1, sizeof(kData1)));
        VerifyOrQuit(msgAppender.GetAppendedLength() == sizeof(kData1));

        VerifyOrQuit(message->GetLength() == sizeof(kData2) + sizeof(kData1));
        VerifyOrQuit(message->Compare(offset, kData1));

        SuccessOrQuit(msgAppender.AppendBytes(kData2, sizeof(kData2)));
        VerifyOrQuit(msgAppender.GetAppendedLength() == sizeof(kData1) + sizeof(kData2));
        VerifyOrQuit(message->Compare(offset, kData1));
        VerifyOrQuit(message->Compare(offset + sizeof(kData1), kData2));
    }

    message.Free();
    testFreeInstance(instance);
}

#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE

static uint16_t sNumFragmentsPassedToHost;

static void HandleIp6ReceiveFragment(otMessage *aMessage, void *aContext)
{
    Message    &message = AsCoreType(aMessage);
    Ip6::Header header;

    OT_UNUSED_VARIABLE(aContext);

    SuccessOrQuit(message.Read(0, header));
    VerifyOrQuit(header.GetNextHeader() == Ip6::kProtoFragment);
    sNumFragmentsPassedToHost++;

    message.Free();
}

void TestFragmentLoopbackToHost(void)
{
    // Send a datagram larger than `kMaxDatagramLength` to an off-mesh
    // destination so that it is fragmented and the fragments are
    // forwarded to the host. Verify that the fragments inherit the
    // loopback-to-host flag of the original message.

    static const uint8_t kPayload[Ip6::kMaxDatagramLength] = {0};
    static const bool    kAllowLoopbackToHost[]            = {true, false};

    Instance    *instance;
    Ip6::Address source;
    Ip6::Address destination;

    printf("TestFragmentLoopbackToHost\n");

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    otIp6SetReceiveCallback(instance, HandleIp6ReceiveFragment, nullptr);

    SuccessOrQuit(source.FromString("2001:db8::1"));
    SuccessOrQuit(destination.FromString("2001:db8::2"));

    for (bool allowLoopbackToHost : kAllowLoopbackToHost)
    {
        OwnedPtr<Message> message;
        Ip6::MessageInfo  messageInfo;

        printf(" - LoopbackToHostAllowed: %s\n", allowLoopbackToHost ? "true" : "false");

        SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
        SuccessOrQuit(message->AppendBytes(kPayload, sizeof(kPayload)));
        message->SetLoopbackToHostAllowed(allowLoopbackToHost);

        messageInfo.SetSockAddr(source);
        messageInfo.SetPeerAddr(destination);

        sNumFragmentsPassedToHost = 0;

        SuccessOrQuit(instance->Get<Ip6::Ip6>().SendDatagram(message.PassOwnership(), messageInfo, Ip6::kProtoUdp));
        VerifyOrQuit(message == nullptr);

        while (otTaskletsArePending(instance))
        {
            otTaskletsProcess(instance);
        }

        printf("   fragments passed to host: %u\n", sNumFragmentsPassedToHost);

        if (allowLoopbackToHost)
        {
            VerifyOrQuit(sNumFragmentsPassedToHost > 1);
        }
        else
        {
            VerifyOrQuit(sNumFragmentsPassedToHost == 0);
        }
    }

    testFreeInstance(instance);
}

#endif // OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE

#if OPENTHREAD_CONFIG_PING_SENDER_ENABLE

static uint16_t sNumEchoRequestsPassedToHost;
static uint16_t sNumEchoRepliesPassedToHost;

static void HandleIp6ReceiveIcmp(otMessage *aMessage, void *aContext)
{
    Message         &message = AsCoreType(aMessage);
    Ip6::Header      header;
    Ip6::Icmp6Header icmpHeader;

    OT_UNUSED_VARIABLE(aContext);

    SuccessOrQuit(message.Read(0, header));
    VerifyOrQuit(header.GetNextHeader() == Ip6::kProtoIcmp6);
    SuccessOrQuit(message.Read(sizeof(header), icmpHeader));

    switch (icmpHeader.GetType())
    {
    case Ip6::Icmp6Header::kTypeEchoRequest:
        sNumEchoRequestsPassedToHost++;
        break;
    case Ip6::Icmp6Header::kTypeEchoReply:
        sNumEchoRepliesPassedToHost++;
        break;
    default:
        VerifyOrQuit(false);
    }

    message.Free();
}

void TestIcmpLoopbackToHost(void)
{
    // Ping one of the device's own (non mesh-local) addresses and
    // verify that both the echo request (from `PingSender`) and the
    // echo reply (from `Icmp`) are passed to the host, independent
    // of `OPENTHREAD_CONFIG_IP6_ALLOW_LOOP_BACK_HOST_DATAGRAMS`.

    Instance          *instance;
    otNetifAddress     netifAddress;
    otPingSenderConfig config;

    printf("TestIcmpLoopbackToHost\n");

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    otIp6SetReceiveCallback(instance, HandleIp6ReceiveIcmp, nullptr);

    ClearAllBytes(netifAddress);
    SuccessOrQuit(AsCoreType(&netifAddress.mAddress).FromString("2001:db8::1"));
    netifAddress.mPrefixLength = 64;
    netifAddress.mPreferred    = true;
    netifAddress.mValid        = true;
    SuccessOrQuit(otIp6AddUnicastAddress(instance, &netifAddress));

    ClearAllBytes(config);
    config.mSource      = netifAddress.mAddress;
    config.mDestination = netifAddress.mAddress;
    config.mCount       = 1;

    sNumEchoRequestsPassedToHost = 0;
    sNumEchoRepliesPassedToHost  = 0;

    SuccessOrQuit(otPingSenderPing(instance, &config));

    while (otTaskletsArePending(instance))
    {
        otTaskletsProcess(instance);
    }

    printf(" - echo requests passed to host: %u, echo replies passed to host: %u\n", sNumEchoRequestsPassedToHost,
           sNumEchoRepliesPassedToHost);

    VerifyOrQuit(sNumEchoRequestsPassedToHost == 1);
    VerifyOrQuit(sNumEchoRepliesPassedToHost == 1);

    otPingSenderStop(instance);
    testFreeInstance(instance);
}

#endif // OPENTHREAD_CONFIG_PING_SENDER_ENABLE

} // namespace ot

int main(void)
{
    static const uint16_t kReserveLengths[] = {0, 33, 400};

    for (uint16_t reservedLength : kReserveLengths)
    {
        ot::TestMessage(reservedLength);
    }

    ot::UnitTester::TestCloning();
    ot::UnitTester::TestMaxLength();
    ot::UnitTester::TestMessagePoolOwnedPtr();
    ot::UnitTester::TestRemoveHeaderReclaim();
#if OPENTHREAD_CONFIG_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE || OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE
    ot::UnitTester::TestTcpBufferQuota();
#endif
    ot::TestAppender();
#if OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
    ot::TestFragmentLoopbackToHost();
#endif
#if OPENTHREAD_CONFIG_PING_SENDER_ENABLE
    ot::TestIcmpLoopbackToHost();
#endif

    printf("All tests passed\n");
    return 0;
}
