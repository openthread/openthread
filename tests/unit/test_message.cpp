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

    Instance    *instance;
    MessagePool *messagePool;
    Message     *message;
    Message     *message2;
    uint8_t      writeBuffer[kMaxSize];
    uint8_t      readBuffer[kMaxSize];
    uint8_t      zeroBuffer[kMaxSize];

    printf("TestMessage(aReservedLength: %u)\n", aReservedLength);

    memset(zeroBuffer, 0, sizeof(zeroBuffer));

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    messagePool = &instance->Get<MessagePool>();

    Random::NonCrypto::FillBuffer(writeBuffer, kMaxSize);

    VerifyOrQuit((message = messagePool->Allocate(Message::kTypeIp6, aReservedLength)) != nullptr);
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

    VerifyOrQuit((message2 = messagePool->Allocate(Message::kTypeIp6, aReservedLength)) != nullptr);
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

    message->Free();
    message2->Free();

    // Verify `RemoveHeader()`

    for (uint16_t offset = 0; offset < kMaxSize; offset += kOffsetStep)
    {
        for (uint16_t length = 0; length <= kMaxSize - offset; length += kLengthStep)
        {
            VerifyOrQuit((message = messagePool->Allocate(Message::kTypeIp6, aReservedLength)) != nullptr);
            SuccessOrQuit(message->AppendBytes(writeBuffer, kMaxSize));

            message->RemoveHeader(offset, length);

            VerifyOrQuit(message->GetLength() == kMaxSize - length);

            SuccessOrQuit(message->Read(0, readBuffer, kMaxSize - length));

            VerifyOrQuit(memcmp(&readBuffer[0], &writeBuffer[0], offset) == 0);
            VerifyOrQuit(memcmp(&readBuffer[offset], &writeBuffer[offset + length], kMaxSize - length - offset) == 0);
            message->Free();
        }
    }

    // Verify `InsertHeader()`

    for (uint16_t offset = 0; offset < kMaxSize; offset += kOffsetStep)
    {
        for (uint16_t length = 0; length <= kMaxSize; length += kLengthStep)
        {
            VerifyOrQuit((message = messagePool->Allocate(Message::kTypeIp6, aReservedLength)) != nullptr);
            SuccessOrQuit(message->AppendBytes(writeBuffer, kMaxSize));

            SuccessOrQuit(message->InsertHeader(offset, length));

            VerifyOrQuit(message->GetLength() == kMaxSize + length);

            SuccessOrQuit(message->Read(0, readBuffer, offset));
            VerifyOrQuit(memcmp(&readBuffer[0], &writeBuffer[0], offset) == 0);

            SuccessOrQuit(message->Read(offset + length, readBuffer, kMaxSize - offset));
            VerifyOrQuit(memcmp(&readBuffer[0], &writeBuffer[offset], kMaxSize - offset) == 0);
            message->Free();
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
        Message     *message;
        Message     *clone;
        uint8_t      buffer[kLength];

        printf("TestCloning()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        messagePool = &instance->Get<MessagePool>();

        // Create a message with specific properties
        message = messagePool->Allocate(Message::kTypeIp6, /* aReserveHeader */ 60);
        VerifyOrQuit(message != nullptr);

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

        // Test 1: Default cloning
        clone = message->Clone<kSameReservedHeader>();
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

        clone->Free();

        // Test 2: Cloning with shorter length
        clone = message->Clone<kSameReservedHeader>(kLength / 2);
        VerifyOrQuit(clone != nullptr);

        VerifyOrQuit(clone->GetLength() == kLength / 2);
        VerifyOrQuit(clone->GetPriority() == message->GetPriority());
        VerifyOrQuit(clone->GetReserved() == message->GetReserved());
        VerifyOrQuit(clone->GetOffset() == 10); // Offset should be preserved if < new length
        VerifyOrQuit(clone->CompareBytes(0, buffer, kLength / 2));

        clone->Free();

        // Test 3: Cloning with shorter length, offset change
        message->SetOffset(80);

        clone = message->Clone<kNoReservedHeader>(kLength / 2);
        VerifyOrQuit(clone != nullptr);

        VerifyOrQuit(clone->GetLength() == kLength / 2);
        VerifyOrQuit(clone->GetPriority() == message->GetPriority());
        VerifyOrQuit(clone->GetReserved() == 0);
        VerifyOrQuit(clone->GetOffset() == 50); // Offset should be updated
        VerifyOrQuit(clone->CompareBytes(0, buffer, kLength / 2));

        clone->Free();

        // Test 4: Cloning with overridden reserved header size
        clone = message->Clone(message->GetLength(), 0);
        VerifyOrQuit(clone != nullptr);

        VerifyOrQuit(clone->GetLength() == message->GetLength());
        VerifyOrQuit(clone->GetPriority() == message->GetPriority());
        VerifyOrQuit(clone->GetReserved() == 0);
        VerifyOrQuit(clone->Compare(0, buffer));

        clone->Free();

        // Test 5: Cloning with all shorter length and different reserved header size
        clone = message->Clone(kLength / 4, 40);
        VerifyOrQuit(clone != nullptr);

        VerifyOrQuit(clone->GetLength() == kLength / 4);
        VerifyOrQuit(clone->GetReserved() == 40);
        VerifyOrQuit(clone->CompareBytes(0, buffer, kLength / 4));

        clone->Free();

        message->Free();
        testFreeInstance(instance);
    }

    static void TestMaxLength(void)
    {
        static constexpr uint16_t kMaxLength     = NumericLimits<uint16_t>::kMax;
        static constexpr uint16_t kReserved      = 48;
        static constexpr uint16_t kPayloadLength = 100;
        static const uint8_t      kPattern[]     = {0x12, 0x34, 0x56, 0x78};

        Instance    *instance;
        MessagePool *messagePool;
        Message     *message;
        uint16_t     expectedBuffers;
        uint16_t     initialBuffers;
        uint16_t     maxPrependBuffers;
        uint16_t     overflowPrepend;
        uint8_t      header[kReserved];

        printf("TestMaxLength()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

        messagePool = &instance->Get<MessagePool>();

        expectedBuffers = static_cast<uint16_t>(
            1 + DivideAndRoundUp<uint32_t>(kMaxLength - Message::kHeadBufferDataSize, Message::kBufferDataSize));

        message = messagePool->Allocate(Message::kTypeOther, /* aReserveHeader */ 0);
        VerifyOrQuit(message != nullptr);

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

        message->Free();

        message = messagePool->Allocate(Message::kTypeIp6, kReserved);
        VerifyOrQuit(message != nullptr);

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

        message->Free();

        if (messagePool->GetFreeBufferCount() >= expectedBuffers)
        {
            message = messagePool->Allocate(Message::kTypeOther, kMaxLength);
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == kMaxLength);
            VerifyOrQuit(message->GetLength() == 0);
            VerifyOrQuit(message->GetBufferCount() == expectedBuffers);
            VerifyOrQuit(message->SetLength(1) == kErrorNoBufs);

            SuccessOrQuit(message->PrependBytes(kPattern, sizeof(kPattern)));
            VerifyOrQuit(message->GetReserved() == kMaxLength - sizeof(kPattern));
            VerifyOrQuit(message->GetLength() == sizeof(kPattern));
            VerifyOrQuit(message->Compare(0, kPattern));

            message->Free();
        }
        else
        {
            VerifyOrQuit(messagePool->Allocate(Message::kTypeOther, kMaxLength) == nullptr);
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

                poolExhaustionQueue.DequeueAndFreeAll();
            }
#endif // !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }

    static void TestUdpSocketOwnedPtr(void)
    {
        struct Footer
        {
            uint32_t mValue;
        };

        static constexpr uint16_t kTestPort  = 12345;
        static const uint8_t      kPayload[] = {0xde, 0xad, 0xbe, 0xef, 0x11, 0x22, 0x33, 0x44};

        Instance      *instance;
        otNetifAddress netifAddress;
        UdpRxContext   rxContext = {kPayload, sizeof(kPayload), 0};
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        uint16_t initialFreeBuffers;
#endif

        printf("TestUdpSocketOwnedPtr()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

        {
            Ip6::Udp::Socket  socket(*instance, HandleTestUdpReceive, &rxContext);
            OwnedPtr<Message> message;
            OwnedPtr<Message> clone;
            Message::Settings settings(kNoLinkSecurity, Message::kPriorityHigh);
            Footer            footer = {0x12345678};
            Ip6::MessageInfo  messageInfo;

            SuccessOrQuit(socket.NewMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityNormal);
            VerifyOrQuit(message->IsLinkSecurityEnabled());

            SuccessOrQuit(socket.NewMessage(settings, message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityHigh);
            VerifyOrQuit(!message->IsLinkSecurityEnabled());

            SuccessOrQuit(socket.NewNetPriorityMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(message->GetPriority() == Message::kPriorityNet);
            VerifyOrQuit(message->IsLinkSecurityEnabled());

            SuccessOrQuit(message->Append(kPayload));
            SuccessOrQuit(message->Append(footer));

            SuccessOrQuit(socket.CloneMessage(*message, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload) + sizeof(footer));
            VerifyOrQuit(clone->Compare(0, kPayload));

            SuccessOrQuit(socket.CloneMessageWithoutFooter(*message, sizeof(footer), clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload));
            VerifyOrQuit(clone->Compare(0, kPayload));

            SuccessOrQuit(socket.CloneMessageWithout<Footer>(*message, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetReserved() == ReservedHeaderSize::kUdpMessage);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload));
            VerifyOrQuit(clone->Compare(0, kPayload));

            SuccessOrQuit(clone->Append(footer));
            SuccessOrQuit(socket.CloneMessageWithout<Footer>(*clone, clone));
            VerifyOrQuit(clone != nullptr);
            VerifyOrQuit(clone->GetLength() == sizeof(kPayload));
            VerifyOrQuit(clone->Compare(0, kPayload));

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            {
                MessageQueue poolExhaustionQueue;

                SuccessOrQuit(socket.CloneMessage(*message, clone));

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                // Cloning into a non-aliased `OwnedPtr` frees its existing buffer first.
                SuccessOrQuit(socket.CloneMessage(*message, clone));
                VerifyOrQuit(clone != nullptr);
                VerifyOrQuit(clone->GetLength() == sizeof(kPayload) + sizeof(footer));
                VerifyOrQuit(clone->Compare(0, kPayload));

                clone.Free();
                ExhaustMessagePool(*instance, poolExhaustionQueue);

                VerifyOrQuit(socket.CloneMessage(*message, clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                VerifyOrQuit(socket.CloneMessageWithoutFooter(*message, sizeof(footer), clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                VerifyOrQuit(socket.CloneMessageWithout<Footer>(*message, clone) == kErrorNoBufs);
                VerifyOrQuit(clone == nullptr);

                // Re-allocating into a non-null `OwnedPtr` frees its existing buffer first.
                SuccessOrQuit(socket.NewMessage(message));
                VerifyOrQuit(message != nullptr);

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                // Self-aliased cloning on OOM frees the existing message and sets the pointer to null.
                VerifyOrQuit(socket.CloneMessage(*message, message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                ExhaustMessagePool(*instance, poolExhaustionQueue);

                VerifyOrQuit(socket.NewMessage(message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                VerifyOrQuit(socket.NewMessage(settings, message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                VerifyOrQuit(socket.NewNetPriorityMessage(message) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                poolExhaustionQueue.DequeueAndFreeAll();
            }
#endif // !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT

            message.Free();
            clone.Free();

            SuccessOrQuit(socket.Open(Ip6::kNetifThreadInternal));
            SuccessOrQuit(socket.Bind(kTestPort));

            SuccessOrQuit(socket.NewMessage(message));
            SuccessOrQuit(message->Append(kPayload));
            VerifyOrQuit(socket.SendTo(message.PassOwnership(), messageInfo) == kErrorInvalidArgs);
            VerifyOrQuit(message == nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

            ClearAllBytes(netifAddress);
            SuccessOrQuit(AsCoreType(&netifAddress.mAddress).FromString("2001:db8::1"));
            netifAddress.mPrefixLength = 64;
            netifAddress.mPreferred    = true;
            netifAddress.mValid        = true;
            SuccessOrQuit(otIp6AddUnicastAddress(instance, &netifAddress));

            SuccessOrQuit(socket.NewMessage(message));
            SuccessOrQuit(message->Append(kPayload));
            messageInfo.SetSockAddr(AsCoreType(&netifAddress.mAddress));
            messageInfo.SetPeerAddr(AsCoreType(&netifAddress.mAddress));
            messageInfo.SetPeerPort(kTestPort);

            SuccessOrQuit(socket.SendTo(message.PassOwnership(), messageInfo));
            VerifyOrQuit(message == nullptr);

            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }

            VerifyOrQuit(rxContext.mCount == 1);

            SuccessOrQuit(socket.Close());
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }

    static void TestIp6SendOwnedPtr(void)
    {
        static constexpr uint16_t kTestPort   = 12345;
        static constexpr uint16_t kTestIcmpId = 0x1234;
        static const uint8_t      kPayload[]  = {0xca, 0xfe, 0xba, 0xbe, 0x55, 0x66, 0x77, 0x88};

        Instance      *instance;
        otNetifAddress netifAddress;
        UdpRxContext   udpRxContext  = {kPayload, sizeof(kPayload), 0};
        IcmpRxContext  icmpRxContext = {kPayload, sizeof(kPayload), kTestIcmpId, 0, 0};
#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        uint16_t initialFreeBuffers;
#endif

        printf("TestIp6SendOwnedPtr()\n");

        instance = static_cast<Instance *>(testInitInstance());
        VerifyOrQuit(instance != nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        initialFreeBuffers = instance->Get<MessagePool>().GetFreeBufferCount();
#endif

        {
            Ip6::Udp::Socket   socket(*instance, HandleTestUdpReceive, &udpRxContext);
            Ip6::Icmp::Handler icmpHandler(HandleTestIcmpReceive, &icmpRxContext);
            OwnedPtr<Message>  message;
            Ip6::MessageInfo   messageInfo;
            Ip6::UdpHeader     udpHeader;

            ClearAllBytes(netifAddress);
            SuccessOrQuit(AsCoreType(&netifAddress.mAddress).FromString("2001:db8::1"));
            netifAddress.mPrefixLength = OT_IP6_PREFIX_BITSIZE;
            netifAddress.mPreferred    = true;
            netifAddress.mValid        = true;

            messageInfo.SetPeerAddr(AsCoreType(&netifAddress.mAddress));

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kIp6Message);
            SuccessOrQuit(message->Append(kPayload));
            VerifyOrQuit(instance->Get<Ip6::Ip6>().SendDatagram(message.PassOwnership(), messageInfo,
                                                                Ip6::kProtoNone) == kErrorInvalidSourceAddress);
            VerifyOrQuit(message == nullptr);

            SuccessOrQuit(instance->Get<Ip6::Icmp>().NewMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kIcmp6Message);
            SuccessOrQuit(message->Append(kPayload));
            VerifyOrQuit(instance->Get<Ip6::Icmp>().SendEchoRequest(message.PassOwnership(), messageInfo,
                                                                    kTestIcmpId) == kErrorInvalidSourceAddress);
            VerifyOrQuit(message == nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

            SuccessOrQuit(otIp6AddUnicastAddress(instance, &netifAddress));
            SuccessOrQuit(socket.Open(Ip6::kNetifThreadInternal));
            SuccessOrQuit(socket.Bind(kTestPort));
            SuccessOrQuit(instance->Get<Ip6::Icmp>().RegisterHandler(icmpHandler));

            messageInfo.SetSockAddr(AsCoreType(&netifAddress.mAddress));
            messageInfo.SetSockPort(kTestPort);
            messageInfo.SetPeerPort(Dns::kMdnsPort);

            SuccessOrQuit(instance->Get<Ip6::Udp>().NewMessage(message));
            VerifyOrQuit(message != nullptr);
            VerifyOrQuit(message->GetReserved() == ReservedHeaderSize::kUdpMessage);
            SuccessOrQuit(message->Append(kPayload));
            VerifyOrQuit(instance->Get<Ip6::Udp>().SendDatagram(message.PassOwnership(), messageInfo) == kErrorDrop);
            VerifyOrQuit(message == nullptr);

            udpHeader.SetSourcePort(kTestPort);
            udpHeader.SetDestinationPort(Dns::kMdnsPort);
            udpHeader.SetLength(sizeof(udpHeader) + sizeof(kPayload));
            udpHeader.SetChecksum(0);

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            SuccessOrQuit(message->Append(udpHeader));
            SuccessOrQuit(message->Append(kPayload));
            VerifyOrQuit(instance->Get<Ip6::Ip6>().SendDatagram(message.PassOwnership(), messageInfo, Ip6::kProtoUdp) ==
                         kErrorDrop);
            VerifyOrQuit(message == nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

#if !OPENTHREAD_CONFIG_IP6_FRAGMENTATION_ENABLE
            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            SuccessOrQuit(message->SetLength(Ip6::kMaxDatagramLength));
            SuccessOrQuit(
                instance->Get<Ip6::Ip6>().SendDatagram(message.PassOwnership(), messageInfo, Ip6::kProtoNone));
            VerifyOrQuit(message == nullptr);

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif
#elif !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
            {
                MessageQueue poolExhaustionQueue;

                SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
                SuccessOrQuit(message->SetLength(Ip6::kMaxDatagramLength));
                ExhaustMessagePool(*instance, poolExhaustionQueue);

                VerifyOrQuit(instance->Get<Ip6::Ip6>().SendDatagram(message.PassOwnership(), messageInfo,
                                                                    Ip6::kProtoNone) == kErrorNoBufs);
                VerifyOrQuit(message == nullptr);

                poolExhaustionQueue.DequeueAndFreeAll();
                VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
            }
#endif

            messageInfo.SetPeerPort(kTestPort);
            udpHeader.SetDestinationPort(kTestPort);

            SuccessOrQuit(instance->Get<Ip6::Ip6>().NewMessage(message));
            SuccessOrQuit(message->Append(udpHeader));
            SuccessOrQuit(message->Append(kPayload));
            SuccessOrQuit(instance->Get<Ip6::Ip6>().SendDatagram(message.PassOwnership(), messageInfo, Ip6::kProtoUdp));
            VerifyOrQuit(message == nullptr);

            SuccessOrQuit(instance->Get<Ip6::Udp>().NewMessage(message));
            SuccessOrQuit(message->Append(kPayload));
            SuccessOrQuit(instance->Get<Ip6::Udp>().SendDatagram(message.PassOwnership(), messageInfo));
            VerifyOrQuit(message == nullptr);

            SuccessOrQuit(instance->Get<Ip6::Icmp>().NewMessage(message));
            SuccessOrQuit(message->Append(kPayload));
            SuccessOrQuit(
                instance->Get<Ip6::Icmp>().SendEchoRequest(message.PassOwnership(), messageInfo, kTestIcmpId));
            VerifyOrQuit(message == nullptr);

            while (otTaskletsArePending(instance))
            {
                otTaskletsProcess(instance);
            }

            VerifyOrQuit(udpRxContext.mCount == 2);
            VerifyOrQuit(icmpRxContext.mRequestCount == 1);
            VerifyOrQuit(icmpRxContext.mReplyCount == 1);

            SuccessOrQuit(instance->Get<Ip6::Icmp>().UnregisterHandler(icmpHandler));
            SuccessOrQuit(socket.Close());
        }

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
        VerifyOrQuit(instance->Get<MessagePool>().GetFreeBufferCount() == initialFreeBuffers);
#endif

        testFreeInstance(instance);
    }

private:
    struct UdpRxContext
    {
        const uint8_t *mPayload;
        uint16_t       mLength;
        uint16_t       mCount;
    };

    struct IcmpRxContext
    {
        const uint8_t *mPayload;
        uint16_t       mLength;
        uint16_t       mId;
        uint16_t       mRequestCount;
        uint16_t       mReplyCount;
    };

#if !OPENTHREAD_CONFIG_MESSAGE_USE_HEAP_ENABLE && !OPENTHREAD_CONFIG_PLATFORM_MESSAGE_MANAGEMENT
    static void ExhaustMessagePool(Instance &aInstance, MessageQueue &aQueue)
    {
        Message *message;

        while ((message = aInstance.Get<MessagePool>().Allocate(Message::kTypeOther)) != nullptr)
        {
            aQueue.Enqueue(*message);
        }

        VerifyOrQuit(aInstance.Get<MessagePool>().GetFreeBufferCount() == 0);
    }
#endif

    static void HandleTestUdpReceive(void *aContext, otMessage *aMessage, const otMessageInfo *aMessageInfo)
    {
        OT_UNUSED_VARIABLE(aMessageInfo);

        UdpRxContext *context = static_cast<UdpRxContext *>(aContext);

        VerifyOrQuit(AsCoreType(aMessage).GetLength() == context->mLength);
        VerifyOrQuit(AsCoreType(aMessage).CompareBytes(0, context->mPayload, context->mLength));
        context->mCount++;
    }

    static void HandleTestIcmpReceive(void                *aContext,
                                      otMessage           *aMessage,
                                      const otMessageInfo *aMessageInfo,
                                      const otIcmp6Header *aIcmpHeader)
    {
        OT_UNUSED_VARIABLE(aMessageInfo);

        IcmpRxContext          *context = static_cast<IcmpRxContext *>(aContext);
        const Message          &message = AsCoreType(aMessage);
        const Ip6::Icmp6Header &header  = AsCoreType(aIcmpHeader);

        VerifyOrQuit(header.GetId() == context->mId);
        VerifyOrQuit(message.DetermineLengthAfterOffset() == context->mLength);
        VerifyOrQuit(message.CompareBytes(message.GetOffset(), context->mPayload, context->mLength));

        switch (header.GetType())
        {
        case Ip6::Icmp6Header::kTypeEchoRequest:
            context->mRequestCount++;
            break;
        case Ip6::Icmp6Header::kTypeEchoReply:
            context->mReplyCount++;
            break;
        default:
            VerifyOrQuit(false);
        }
    }
};

void TestAppender(void)
{
    const uint8_t kData1[] = {0x01, 0x02, 0x03, 0x04};
    const uint8_t kData2[] = {0xff, 0xee, 0xdd, 0xcc, 0xbb, 0xaa};

    static constexpr uint16_t kMaxBufferSize = sizeof(kData1) * 2 + sizeof(kData2);

    Instance               *instance;
    Message                *message;
    uint8_t                 buffer[kMaxBufferSize];
    uint8_t                 zeroBuffer[kMaxBufferSize];
    Appender                bufAppender(buffer, sizeof(buffer));
    Data<kWithUint16Length> data;

    printf("TestAppender\n");

    instance = static_cast<Instance *>(testInitInstance());
    VerifyOrQuit(instance != nullptr);

    message = instance->Get<MessagePool>().Allocate(Message::kTypeIp6);
    VerifyOrQuit(message != nullptr);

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

    message->Free();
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
    ot::UnitTester::TestUdpSocketOwnedPtr();
    ot::UnitTester::TestIp6SendOwnedPtr();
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
